"""A small IMAP and SMTP server for tests. Only listens on this computer.

Run it directly to try the app by hand: python tests/mail_server.py [mails]
"""
import base64
import datetime, hashlib, ipaddress, os, re, secrets, socket, ssl, sys, tempfile, threading, time


def certificate():
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "localhost")])
    now = datetime.datetime.now(datetime.timezone.utc)
    made = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(1).not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=9))
            .add_extension(x509.SubjectAlternativeName([x509.DNSName("localhost"), x509.IPAddress(ipaddress.ip_address("127.0.0.1"))]), False)
            .sign(key, hashes.SHA256()))
    pem = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
    pem += made.public_bytes(serialization.Encoding.PEM)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    with tempfile.NamedTemporaryFile(delete=False) as file:
        file.write(pem)
    context.load_cert_chain(file.name)
    os.unlink(file.name)
    return context, hashlib.sha256(made.public_bytes(serialization.Encoding.DER)).hexdigest()


def quoted(text):
    return "NIL" if text is None else '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


class Mail:
    def __init__(self, uid, headers, parts, date, flags=()):
        """parts: [(mime, charset, encoding, name, content id, disposition, bytes)]"""
        self.uid, self.headers, self.parts, self.date, self.flags = uid, headers, parts, date, set(flags)
        self.modseq = 1

    def structure(self):
        def one(part):
            mime, charset, encoding, name, cid, disposition, data = part
            kind, sub = mime.split("/")
            params = [x for k, v in (("charset", charset), ("name", name)) if v for x in (k, v)]
            shown = "(" + " ".join(map(quoted, params)) + ")" if params else "NIL"
            where = f'("{disposition}" ' + (f'("filename" {quoted(name)})' if name else "NIL") + ")" if disposition else "NIL"
            lines = f" {data.count(10)}" if kind == "text" else ""
            return f'("{kind}" "{sub}" {shown} {quoted(cid)} NIL "{encoding}" {len(data)}{lines} NIL {where} NIL NIL)'
        if len(self.parts) == 1:
            return one(self.parts[0])
        return "(" + "".join(map(one, self.parts)) + ' "mixed" NIL NIL NIL NIL)'


class Folder:
    def __init__(self, role=""):
        self.role, self.mails, self.next, self.validity, self.modseq = role, {}, 1, 1, 1


class Server:
    def __init__(self, user, password, tls=True, features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE QUOTA",
                 prefix="", delimiter="/", keywords=True, token=None):
        """prefix: what comes before every folder but the inbox, like "INBOX."."""
        self.prefix, self.delimiter, self.keywords = prefix, delimiter, keywords
        self.shared = ""  # where the folders of others begin
        self.before_idle = None  # what happens elsewhere at the worst moment
        self.token = token  # called for the token that is good now; there is no password then
        self.user, self.password, self.features = user, password, features
        self.context, self.fingerprint = certificate()
        self.tls = tls
        self.lock = threading.RLock()
        self.folders = {"INBOX": Folder(), "Sent": Folder("\\Sent"), "Drafts": Folder("\\Drafts"),
                        "Archive": Folder("\\Archive"), "Junk": Folder("\\Junk"), "Trash": Folder("\\Trash"),
                        "Klanten/N&AOk-on": Folder()}
        self.folders = {path if path == "INBOX" else prefix + path.replace("/", delimiter): folder
                        for path, folder in self.folders.items()}
        self.sent, self.say = [], {}  # mails that were sent, and other answers for MAIL, DATA or an address
        self.log, self.refuse, self.connections, self.logins = [], set(), [], 0
        self.imap_port = self.listen(self.imap)
        self.smtp_port = self.listen(self.smtp)
        self.stamps = []
        self.subscribed = {"INBOX", "Sent"}
        self.post, self.scripts, self.active = {}, {}, None  # mail waiting for POP3; filters on the server
        self.pop_port = self.listen(self.pop)
        self.sieve_port = self.listen(self.sieve, upgrade=True)

    def listen(self, handler, upgrade=False):
        """upgrade: ManageSieve starts open and switches to TLS on request."""
        listener = socket.create_server(("127.0.0.1", 0))

        def session(connection):
            try:
                if self.tls:
                    if upgrade:
                        connection.sendall(b'"SIEVE" "nothing yet"\r\n"STARTTLS"\r\nOK\r\n')
                        while not connection.recv(100).startswith(b"STARTTLS"):
                            pass
                        connection.sendall(b"OK\r\n")
                    connection = self.context.wrap_socket(connection, server_side=True)
                self.connections.append(connection)
                handler(connection, connection.makefile("rb"))
            except (OSError, ValueError):
                pass
            finally:
                connection.close()

        def accept():
            while True:
                threading.Thread(target=session, args=(listener.accept()[0],), daemon=True).start()
        threading.Thread(target=accept, daemon=True).start()
        return listener.getsockname()[1]

    def drop(self):
        for connection in self.connections:
            try:
                connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self.connections.clear()

    # ---- What tests change ----

    def add(self, folder, subject, sender="Ada <ada@example.org>", to=None, text="Hello", html=None, files=(),
            date=None, flags=(), extra="", message_id=None):
        with self.lock:
            box = self.folders[folder]
            uid = box.next
            box.next += 1
            date = date or time.time()
            headers = (f"From: {sender}\r\nTo: {to or self.user}\r\nSubject: {subject}\r\n"
                       f"Message-ID: {message_id or f'<{folder}.{uid}@example.org>'}\r\n{extra}\r\n")
            parts = []
            if text is not None:
                parts.append(("text/plain", "utf-8", "8bit", None, None, None, text.encode()))
            if html is not None:
                parts.append(("text/html", "utf-8", "8bit", None, None, None, html.encode()))
            mail = Mail(uid, headers.encode(), parts + list(files), date, flags)
            self.touch(box, mail)
            box.mails[uid] = mail
            return uid

    def keep(self, folder, raw, flags=()):
        """Stores a whole mail, the way a mail program or another server hands it over."""
        import email

        with self.lock:
            box = self.folders[folder]
            raw = raw.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
            message = email.message_from_bytes(raw)
            parts = []
            for part in message.walk():
                if part.is_multipart():
                    continue
                data = part.get_payload().encode()
                kind = part.get_content_disposition()
                parts.append((part.get_content_type(), part.get_content_charset(), part.get("Content-Transfer-Encoding", "7bit"),
                              part.get_filename(), kind, (part.get("Content-ID") or "").strip("<>") or None, data))
            uid = box.next
            box.next += 1
            mail = Mail(uid, raw[:raw.index(b"\r\n\r\n") + 4], parts, time.time(), flags)
            mail.raw = raw
            self.touch(box, mail)
            box.mails[uid] = mail
            return uid

    def touch(self, box, mail):
        box.modseq += 1
        mail.modseq = box.modseq

    def flag(self, folder, uid, flag, on=True):
        with self.lock:
            box = self.folders[folder]
            flags = box.mails[uid].flags  # in any mix of capitals
            flags -= {one for one in flags if one.lower() == flag.lower()}
            if on:
                flags.add(flag)
            self.touch(box, box.mails[uid])

    def delete(self, folder, uid):
        with self.lock:
            del self.folders[folder].mails[uid]
            self.folders[folder].modseq += 1

    # ---- IMAP ----

    def picked(self, box, numbers):
        top = max(box.mails, default=0)
        for part in numbers.split(","):
            first, _, last = part.partition(":")
            first = top if first == "*" else int(first)
            last = first if not last else top if last == "*" else int(last)
            first, last = min(first, last), max(first, last)
            if last - first > len(box.mails):
                yield from (uid for uid in sorted(box.mails) if first <= uid <= last)
            else:
                yield from (uid for uid in range(first, last + 1) if uid in box.mails)

    def proven(self, line):
        import base64
        return base64.b64decode(line).decode() == f"user={self.user}\x01auth=Bearer {self.token()}\x01\x01"

    def imap(self, connection, reader):
        def send(data):
            connection.sendall((data if isinstance(data, bytes) else data.encode()) + b"\r\n")

        send("* OK ready")
        box, name, signed_in = None, "", False
        while line := reader.readline():
            line = line.rstrip(b"\r\n")
            while found := re.search(rb"\{(\d+)(\+?)\}$", line):
                if not found[2]: send("+ go on")
                if b" APPEND " in line:
                    raw = reader.read(int(found[1]))
                    line = line[:found.start()] + b"literal" + reader.readline().rstrip(b"\r\n")
                    break
                line = line[:found.start()] + quoted(reader.read(int(found[1])).decode()).encode() + reader.readline().rstrip(b"\r\n")
            tag, _, rest = line.decode().partition(" ")
            word = rest.split(" ")[0].upper()
            if word == "UID":
                word = "UID " + rest.split(" ")[1].upper()
            args = rest[len(word) + 1:]
            self.log.append(word if word in ("LOGIN", "AUTHENTICATE") else rest)
            if word in self.refuse:
                send(f"{tag} NO [CANNOT] refused by the test")
                continue
            if word == "CAPABILITY":
                send("* CAPABILITY IMAP4rev1 " + self.features)
            elif word == "LOGIN":
                self.logins += 1
                user, password = [re.sub(r"\\(.)", r"\1", x) for x in re.findall(r'"((?:[^"\\]|\\.)*)"', args)]
                if (user, password) != (self.user, self.password):
                    send(f"{tag} NO [AUTHENTICATIONFAILED] wrong password")
                    continue
                signed_in = True
            elif word == "AUTHENTICATE" and self.token:
                self.logins += 1
                send("+ ")
                if not self.proven(reader.readline()):
                    send("+ eyJzdGF0dXMiOiI0MDAifQ==")
                    assert reader.readline() == b"\r\n"
                    send(f"{tag} NO [AUTHENTICATIONFAILED] wrong token")
                    continue
                signed_in = True
            elif word == "LOGOUT":
                send("* BYE")
                send(f"{tag} OK done")
                return
            elif word == "NOOP":
                pass
            elif not signed_in:
                send(f"{tag} BAD sign in first")
                continue
            elif word == "LIST":
                with self.lock:
                    for path, folder in self.folders.items():
                        other = bool(self.shared) and path.startswith(self.shared)
                        if other != (bool(self.shared) and f'"{self.shared}*"' in args):
                            continue
                        send(f'* LIST (\\HasNoChildren{" " + folder.role if folder.role else ""}) {quoted(self.delimiter)} {quoted(path)}')
            elif word == "APPEND":
                path, flags, stamp = re.match(r'"(.*?)" (?:\((.*?)\))? ?(?:"(.*?)")?', args).groups()
                self.stamps.append(stamp)
                with self.lock:
                    self.keep(path, raw, set((flags or "").split()))
            elif word == "NAMESPACE":
                send(f'* NAMESPACE (({quoted(self.prefix)} {quoted(self.delimiter)})) {"((" + quoted(self.shared) + " " + quoted(self.delimiter) + "))" if self.shared else "NIL"} NIL')
            elif word in ("SUBSCRIBE", "UNSUBSCRIBE"):
                path = re.findall(r'"([^"]*)"', args)[0]
                with self.lock:
                    (self.subscribed.add if word == "SUBSCRIBE" else self.subscribed.discard)(path)
            elif word == "LSUB":
                for path in sorted(self.subscribed):
                    send(f'* LSUB () {quoted(self.delimiter)} {quoted(path)}')
            elif word == "GETQUOTAROOT":
                send('* QUOTAROOT "INBOX" ""')
                send('* QUOTA "" (MESSAGE 5 100 STORAGE 10 512)')
            elif word in ("CREATE", "RENAME", "DELETE"):
                paths = re.findall(r'"([^"]*)"', args)
                with self.lock:
                    wrong = (paths[-1] in self.folders) != (word == "DELETE") or (word != "CREATE" and paths[0] not in self.folders)
                    wrong = wrong or not paths[0].isascii() or not paths[-1].startswith(self.prefix) or (word != "CREATE" and paths[0] == name)
                    if wrong:
                        send(f"{tag} NO not possible")
                        continue
                    if word == "CREATE":
                        self.folders[paths[0]] = Folder()
                    elif word == "DELETE":
                        self.deleted_with = getattr(self, "deleted_with", 0) + len(self.folders.pop(paths[0]).mails)
                    else:
                        self.folders = {paths[1] + path[len(paths[0]):] if (path + self.delimiter).startswith(paths[0] + self.delimiter)
                                        else path: folder for path, folder in self.folders.items()}
            elif word == "SELECT":
                name = re.match(r'"?([^"]*)"?', args)[1]
                box = self.folders.get(name)
                if not box:
                    send(f"{tag} NO [NONEXISTENT] no such folder")
                    continue
                with self.lock:
                    opened = box.modseq
                    send(f"* {len(box.mails)} EXISTS")
                    send(f"* OK [UIDVALIDITY {box.validity}] valid")
                    send(f"* OK [UIDNEXT {box.next}] next")
                    send(f"* OK [PERMANENTFLAGS (\\Seen \\Flagged \\Deleted{' ' + chr(92) + '*' if self.keywords else ''})] kept")
                    if "CONDSTORE" in self.features:
                        send(f"* OK [HIGHESTMODSEQ {box.modseq}] highest")
                send(f"{tag} OK [READ-WRITE] done")
                continue
            elif word == "UID SEARCH":
                with self.lock:
                    uids = [uid for uid in sorted(box.mails) if ("\\Deleted" in box.mails[uid].flags) == args.startswith("DELETED")]
                    raw = re.search(r'X-GM-RAW "(.*)"$', args)
                    if raw and not raw[1].isascii() and "CHARSET UTF-8" not in args:
                        send(f"{tag} BAD characters without a charset")
                        continue
                    if raw and (sender := re.match(r"from:(\S+)$", raw[1])):
                        uids = [uid for uid in uids if sender[1].encode() in re.search(rb"(?i)from: *(.*)", box.mails[uid].headers)[1]]
                    elif raw and "has:nouserlabels" not in raw[1]:
                        uids = [uid for uid in uids if raw[1].encode() in box.mails[uid].headers]
                    elif raw:
                        # What is in another folder too is not archived.
                        others = {re.search(rb"(?i)message-id: *(\S+)", m.headers)[1] for f in self.folders.values() if f is not box
                                  for m in f.mails.values()}
                        uids = [uid for uid in uids if re.search(rb"(?i)message-id: *(\S+)", box.mails[uid].headers)[1] not in others]
                    if found := re.search(r'TEXT "(.*)"$', args):
                        uids = [uid for uid in uids if found[1].lower().encode() in (box.mails[uid].headers + b"".join(part[6] for part in box.mails[uid].parts)).lower()]
                    if found := re.search(r"SINCE (\S+)", args):
                        since = datetime.datetime.strptime(found[1], "%d-%b-%Y").timestamp()
                        uids = [uid for uid in uids if box.mails[uid].date >= since]
                    if found := re.search(r'MESSAGE-ID "?([^" ]*)', args, re.I):
                        uids = [uid for uid in uids if found[1].encode() in box.mails[uid].headers]
                send("* SEARCH " + " ".join(map(str, uids)))
            elif word == "UID FETCH":
                numbers, what = args.split(" ", 1)
                changed = re.search(r"CHANGEDSINCE (\d+)", what)
                out = []
                with self.lock:
                    for uid in self.picked(box, numbers):
                        mail = box.mails[uid]
                        if changed and mail.modseq <= int(changed[1]):
                            continue
                        items = [f"UID {uid}".encode()]
                        if "FLAGS" in what:
                            items.append(f"FLAGS ({' '.join(mail.flags)})".encode())
                        if "INTERNALDATE" in what:
                            items.append(time.strftime('INTERNALDATE "%d-%b-%Y %H:%M:%S +0000"', time.gmtime(mail.date)).encode())
                        if "BODYSTRUCTURE" in what:
                            items.append(b"BODYSTRUCTURE " + mail.structure().encode())
                        if found := re.search(r"BODY\.PEEK(\[HEADER.*?\])", what):
                            items.append(f"BODY{found[1]} {{{len(mail.headers)}}}\r\n".encode() + mail.headers)
                        if "BODY.PEEK[]" in what:
                            whole = getattr(mail, "raw", None) or mail.headers + mail.parts[0][6]
                            items.append(f"BODY[] {{{len(whole)}}}\r\n".encode() + whole)
                        for section in re.findall(r"BODY\.PEEK\[([\d.]+)\]", what):
                            data = mail.parts[int(section) - 1][6]
                            items.append(f"BODY[{section}] {{{len(data)}}}\r\n".encode() + data)
                        out.append(b"* 1 FETCH (" + b" ".join(items) + b")\r\n")
                connection.sendall(b"".join(out))
            elif word == "UID STORE":
                numbers, how, flag = args.split(" ")[0], args.split(" ")[1], re.search(r"\((.*?)\)", args)[1]
                with self.lock:
                    for uid in list(self.picked(box, numbers)):
                        self.flag(name, uid, flag, how[0] == "+")
            elif word in ("UID MOVE", "UID COPY"):
                numbers, target = args.split(" ", 1)
                target = self.folders.get(target.strip('"'))
                with self.lock:
                    olds, news = list(self.picked(box, numbers)), []
                    for uid in olds:
                        mail = box.mails[uid]
                        copy = Mail(target.next, mail.headers, mail.parts, mail.date, mail.flags)
                        self.touch(target, copy)
                        target.mails[copy.uid] = copy
                        target.next += 1
                        news.append(copy.uid)
                        if word == "UID MOVE":
                            del box.mails[uid]
                    code = ""
                    if "UIDPLUS" in self.features and olds:
                        code = f"[COPYUID {target.validity} {','.join(map(str, olds))} {','.join(map(str, news))}] "
                if word == "UID MOVE":
                    send(f"* OK {code}moved")
                    code = ""
                send(f"{tag} OK {code}done")
                continue
            elif word == "EXPUNGE":
                with self.lock:
                    for uid in [uid for uid, mail in box.mails.items() if "\\Deleted" in mail.flags]:
                        del box.mails[uid]
            elif word == "UID EXPUNGE":
                with self.lock:
                    for uid in list(self.picked(box, args)):
                        if "\\Deleted" in box.mails[uid].flags:
                            del box.mails[uid]
            elif word == "IDLE":
                if self.before_idle:
                    self.before_idle()
                send("+ idling")
                done = threading.Event()

                def watch():
                    seen = opened  # a server reports everything since SELECT
                    while not done.wait(0.03):
                        if box.modseq != seen:
                            seen = box.modseq
                            try:
                                send(f"* {len(box.mails)} EXISTS")
                            except OSError:
                                return
                watcher = threading.Thread(target=watch, daemon=True)
                watcher.start()
                reader.readline()
                done.set()
                watcher.join()
            else:
                send(f"{tag} BAD unknown command")
                continue
            send(f"{tag} OK done")

    # ---- SMTP ----

    def smtp(self, connection, reader):
        import base64

        def send(text):
            connection.sendall(text.encode() + b"\r\n")

        send("220 ready")
        proven = False
        while line := reader.readline():
            word, _, rest = line.decode().strip().partition(" ")
            if word.upper() == "EHLO":
                send("250-localhost\r\n250-SIZE 30000000\r\n250-DSN\r\n250-SMTPUTF8\r\n250 AUTH " + ("XOAUTH2" if self.token else "PLAIN LOGIN"))
            elif word.upper() == "AUTH":
                good = self.proven(rest.split(" ")[1]) if self.token else base64.b64decode(rest.split(" ")[1]).decode().split("\0")[1:] == [self.user, self.password]
                send("235 welcome" if good else "535 wrong password")
                proven = good
            elif word.upper() == "MAIL" and proven:
                sender, to = rest, []
                send(self.say.get("MAIL", "250 ok"))
            elif word.upper() == "RCPT" and proven:
                to.append(rest)
                send(self.say.get(re.search("<(.*?)>", rest)[1], "250 ok"))
            elif word.upper() == "DATA" and proven:
                send("354 go on")
                data = b""
                while (part := reader.readline()) != b".\r\n":
                    data += part[1:] if part.startswith(b".") else part
                if self.say.get("DATA") == "hang up":
                    connection.shutdown(socket.SHUT_RDWR)
                    return
                self.sent.append((sender, to, data))
                send(self.say.get("DATA", "250 ok"))
            elif word.upper() == "QUIT":
                send("221 bye")
                return
            else:
                send("500 what")


    # ---- ManageSieve ----

    def sieve(self, connection, reader):
        def send(text):
            connection.sendall(text.encode() + b"\r\n")

        proven = False
        send('"IMPLEMENTATION" "test"\r\n"SASL" "PLAIN"\r\n"SIEVE" "fileinto imap4flags vacation date relational body mailbox"\r\nOK')
        while line := reader.readline().decode().rstrip("\r\n"):
            literal = None
            if found := re.search(r"\{(\d+)\+\}$", line):
                literal = reader.read(int(found[1])).decode()
                reader.readline()
            if line.startswith("AUTHENTICATE"):
                token = literal or re.findall(r'"([^"]*)"', line)[-1]
                proven = base64.b64decode(token).decode().split("\0")[1:] == [self.user, self.password]
                send("OK" if proven else 'NO "wrong"')
            elif line.startswith("LISTSCRIPTS") and proven:
                for name in self.scripts:
                    send(f'"{name}"' + (" ACTIVE" if name == self.active else ""))
                send("OK")
            elif line.startswith("PUTSCRIPT") and proven:
                self.scripts[re.findall(r'"([^"]*)"', line)[0]] = literal
                send("OK")
            elif line.startswith("SETACTIVE") and proven:
                self.active = re.findall(r'"([^"]*)"', line)[0]
                send("OK")
            elif line.startswith("LOGOUT"):
                send("OK")
                return
            else:
                send('NO "what"')

    # ---- POP3 ----

    def pop(self, connection, reader):
        def send(text):
            connection.sendall(text.encode() + b"\r\n")

        send("+OK ready")
        name, proven, gone = "", False, set()
        numbers = {i + 1: uidl for i, uidl in enumerate(self.post)}
        while line := reader.readline():
            word, _, rest = line.decode().strip().partition(" ")
            self.log.append(line.decode().strip())
            if word == "USER":
                name = rest
                send("+OK")
            elif word == "PASS":
                proven = (name, rest) == (self.user, self.password)
                send("+OK" if proven else "-ERR [AUTH] wrong")
            elif word == "UIDL" and proven:
                send("+OK")
                for number, uidl in numbers.items():
                    send(f"{number} {uidl}")
                send(".")
            elif word == "RETR" and proven:
                send("+OK")
                for part in self.post[numbers[int(rest)]].split(b"\r\n"):
                    connection.sendall((b"." if part.startswith(b".") else b"") + part + b"\r\n")
                send(".")
            elif word == "DELE" and proven:
                gone.add(numbers[int(rest)])
                send("+OK")
            elif word == "QUIT":
                for uidl in gone:
                    del self.post[uidl]
                send("+OK bye")
                return
            else:
                send("-ERR what")


PIXEL = b"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=="


def fill(server, count=2000):
    """A mailbox with a bit of everything."""
    now = time.time()
    people = ["Mara Vos <mara@example.org>", "Build Bot <ci@example.com>", "=?utf-8?q?Ren=C3=A9_Kok?= <rene@example.net>"]
    for i in range(count, 0, -1):
        server.add("INBOX", f"Status report {i}", people[i % 3], date=now - 3600 * i, flags=() if i < 30 else ("\\Seen",),
                   text=f"Report number {i}\n\nNothing burned down today.")
    server.add("INBOX", "Your account is locked", "\"service@bank.example\" <x91@cheap-host.example>", date=now - 500,
               extra="Reply-To: help@other.example\r\nAuthentication-Results: mx; spf=fail; dmarc=fail\r\n", text=None,
               html='<p>Dear customer, <a href="https://evil.example/login">www.bank.example</a> <img src="https://evil.example/t.gif"></p>')
    server.add("INBOX", "Invoice with attachment", date=now - 200, text="See attached.",
               files=[("application/pdf", None, "base64", "invoice.pdf", None, "attachment", b"JVBERi0xLjQK"),
                      ("application/octet-stream", None, "base64", "invoice.pdf.exe", None, "attachment", b"TVo=")])
    server.add("INBOX", "Logo inside", date=now - 100, text=None, html='<h1>Hi</h1><img width="40" height="40" src="cid:logo@x">',
               files=[("image/png", None, "base64", "logo.png", "<logo@x>", "inline", PIXEL)])
    server.add("Klanten/N&AOk-on", "New sign, who dis", people[0], date=now - 9000)


if __name__ == "__main__":
    server = Server("test@localhost", secrets.token_hex(4))
    fill(server, int(sys.argv[1]) if len(sys.argv) > 1 else 2000)
    print(f"IMAP 127.0.0.1:{server.imap_port} and SMTP 127.0.0.1:{server.smtp_port}, SSL/TLS\n"
          f"user {server.user}, password {server.password}\ncertificate {server.fingerprint}", flush=True)
    while True:
        time.sleep(60)
