"""Tests the mail engine against tests/mail_server.py. Build the target mail_tests first."""
import base64, concurrent.futures, email.message, email.policy, json, os, pathlib, queue, re, secrets, sqlite3, subprocess, sys, tempfile, threading, time

from mail_server import PIXEL, Server, fill
from pst_file import PstFile
from web_server import serve, Dav, Provider, browser

EXE = pathlib.Path(__file__).parent.parent / "build/Release/mail_tests.exe"


PIXEL_DATA = base64.b64decode(PIXEL)


class Engine:
    """Mirrors what the UI keeps: mails, folders and status."""

    def __init__(self, database, **environment):
        self.process = subprocess.Popen([EXE, "engine", database], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8",
                                        env={**os.environ, **environment})
        self.answers, self.mails, self.folders, self.status = queue.Queue(), {}, {}, {}
        self.outbox, self.news = [], []
        self.planner, self.browse = {}, queue.Queue()
        self.loaded, self.refused, self.output = False, 0, []
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.process.stdout:
            self.output.append(line)
            kind, _, rest = line.strip().partition(" ")
            if kind != "event":
                name, _, data = rest.partition(" ")
                self.answers.put((kind, name, json.loads(data)))
                continue
            event = json.loads(rest)
            match event["type"]:
                case "mails/put": self.mails.update({mail["id"]: mail for mail in event["mails"]})
                case "mails/remove": [self.mails.pop(mail, None) for mail in event["ids"]]
                case "mails/loaded": self.loaded = True
                case "mails/refused": self.refused += event["count"]
                case "folders": self.folders = {f["name"]: f["id"] for f in event["folders"]}
                case "account/status": self.status = event
                case "planner/status": self.planner = event
                case "outbox": self.outbox = event["items"]
                case "outbox/sent" | "outbox/failed" | "outbox/notKept": self.news.append(event)
                case "import/done": self.news.append(event)
                case "browse": self.browse.put(event["url"])
                case "failed": print("ENGINE", event)

    def ask(self, name, payload=None, ok=True):
        text = str(payload) if name == "file" else json.dumps(payload or {})
        self.process.stdin.write(f"{name} {text}\n")
        self.process.stdin.flush()
        kind, answered, data = self.answers.get(timeout=20)
        assert answered == name, (answered, name)
        assert (kind == "ok") == ok, (kind, data)
        return data

    def inside(self, folder):
        return {m["subject"]: m for m in list(self.mails.values()) if m["folder"] == self.folders.get(folder)}

    def close(self):
        self.process.stdin.close()
        self.process.wait(10)


def until(what, seconds=15):
    end = time.time() + seconds
    while not (value := what()):
        assert time.time() < end, "waited too long"
        time.sleep(0.01)
    return value


def config(server, **more):
    def one(port):
        return {"host": "127.0.0.1", "port": port, "security": "tls" if server.tls else "none", "user": server.user,
                "certificate": server.fingerprint}
    return {"name": "Test", "address": server.user, "imap": one(server.imap_port), "smtp": one(server.smtp_port), **more}


def ready(engine):
    until(lambda: engine.status.get("state") == "ready")


def setup(folder, **options):
    server = Server("ada@localhost", secrets.token_hex(8) + '"\\', **options)
    return server, Engine(str(folder / "mail.db"))


def test_whole_life(folder):
    server, engine = setup(folder)
    fill(server, 1500)
    assert engine.ask("app/load")["accounts"] == []
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    assert len(engine.inside("INBOX")) == 1503 and "New sign, who dis" in engine.inside("Klanten/Néon")

    bad = engine.inside("INBOX")["Your account is locked"]
    assert set(bad["signals"].split()) == {"auth", "name", "reply"}, bad
    body = engine.ask("mail/body", {"id": bad["id"]})
    assert body["misleadingLink"] and "Dear customer" in body["html"]
    assert engine.inside("INBOX")["Status report 3"]["signals"] == ""
    logo = engine.ask("mail/body", {"id": engine.inside("INBOX")["Logo inside"]["id"]})
    assert "data:image/png;base64,iVBOR" in logo["html"] and logo["attachments"] == []
    files = engine.ask("mail/body", {"id": engine.inside("INBOX")["Invoice with attachment"]["id"]})["attachments"]
    assert [f["name"] for f in files] == ["invoice.pdf", "invoice.pdf.exe"]
    assert base64.b64decode(engine.ask("file", files[0]["id"])["data"]) == b"%PDF-1.4\n"

    # New mail comes in by itself.
    server.add("INBOX", "Ping")
    until(lambda: "Ping" in engine.inside("INBOX"), 3)
    # What happens elsewhere shows up here.
    uid = next(u for u, m in server.folders["INBOX"].mails.items() if b"Status report 5\r" in m.headers)
    server.flag("INBOX", uid, "\\Flagged")
    until(lambda: engine.inside("INBOX")["Status report 5"]["flagged"], 3)
    server.delete("INBOX", uid)
    until(lambda: "Status report 5" not in engine.inside("INBOX"), 3)
    # What happens here reaches the server.
    ping = engine.inside("INBOX")["Ping"]
    engine.ask("mails/change", {"changes": [{"id": ping["id"], "unread": False, "flagged": True, "folder": engine.folders["Trash"]}]})
    until(lambda: any(b"Ping" in m.headers and m.flags == {"\\Seen", "\\Flagged"} for m in server.folders["Trash"].mails.values()), 3)
    engine.ask("mails/change", {"changes": [{"id": ping["id"], "folder": engine.folders["INBOX"]}]})
    until(lambda: any(b"Ping" in m.headers for m in server.folders["INBOX"].mails.values()), 3)
    assert not server.folders["Trash"].mails

    assert engine.ask("mails/search", {"text": "report 77"})
    # A lost connection repairs itself and what was done meanwhile is not lost.
    server.drop()
    until(lambda: engine.status["state"] == "offline", 5)
    engine.ask("mails/change", {"changes": [{"id": engine.inside("INBOX")["Status report 9"]["id"], "folder": engine.folders["Archive"]}]})
    until(lambda: server.folders["Archive"].mails, 8)
    ready(engine)

    count = len(server.folders["INBOX"].mails)
    engine.close()
    server.add("INBOX", "While closed")
    log = len(server.log)
    engine = Engine(str(folder / "mail.db"))
    assert len(engine.ask("app/load")["accounts"]) == 1
    until(lambda: engine.loaded)
    until(lambda: "While closed" in engine.inside("INBOX") if engine.folders else False)
    ready(engine)
    assert len(engine.inside("INBOX")) == count + 1, (len(engine.inside("INBOX")), count)
    assert not [line for line in server.log[log:] if "BODYSTRUCTURE" in line and ":" in line.split(" ")[2]], "fetched again"
    # A renumbered folder is read again from scratch.
    with server.lock:
        server.folders["INBOX"].validity = 2
    engine.ask("sync/now")
    time.sleep(0.3)
    until(lambda: len(engine.inside("INBOX")) == count + 1)

    everything = (folder / "mail.db").read_bytes() + "".join(engine.output).encode()
    assert server.password.encode() not in everything and json.dumps(server.password).encode() not in everything
    account = engine.ask("app/load")["accounts"][0]["id"]
    engine.ask("account/remove", {"id": account})
    assert engine.ask("app/load")["accounts"] == []
    engine.close()


def test_simple_server(folder):
    """No IDLE, MOVE, UIDPLUS or CONDSTORE."""
    server, engine = setup(folder, tls=False, features="")
    for i in range(20):
        server.add("INBOX", f"Mail {i}")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    old = engine.inside("INBOX")["Mail 3"]["id"]
    engine.ask("mails/change", {"changes": [{"id": old, "folder": engine.folders["Trash"]}]})
    until(lambda: server.folders["Trash"].mails, 3)
    engine.ask("sync/now")
    time.sleep(1)
    assert engine.inside("Trash")["Mail 3"]["id"] == old and "Mail 3" not in engine.inside("INBOX")
    assert len(engine.mails) == 20
    server.flag("INBOX", 5, "\\Seen")
    engine.ask("sync/now")
    until(lambda: not engine.inside("INBOX")["Mail 4"]["unread"], 3)
    engine.close()


def test_refused(folder):
    server, engine = setup(folder)
    server.add("INBOX", "Stay")
    server.refuse = {"UID MOVE", "UID STORE"}
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    mail = engine.inside("INBOX")["Stay"]["id"]
    engine.ask("mails/change", {"changes": [{"id": mail, "unread": False}]})
    until(lambda: engine.refused == 1, 3)
    engine.ask("mails/change", {"changes": [{"id": mail, "folder": engine.folders["Trash"]}]})
    until(lambda: engine.refused == 2, 3)
    assert engine.mails[mail]["folder"] == engine.folders["INBOX"] and engine.mails[mail]["unread"]
    engine.close()


def test_security(folder):
    server, engine = setup(folder)
    unknown = config(server)
    for part in ("imap", "smtp"):
        unknown[part] = {**unknown[part], "certificate": ""}
    result = engine.ask("account/test", {"config": unknown, "password": server.password})
    for part in ("imap", "smtp"):
        assert result[part]["code"] == "certificate" and result[part]["certificate"].lower() == server.fingerprint, result
    assert server.logins == 0, "signed in on an unknown certificate"
    other = config(server)
    other["imap"]["certificate"] = "0" * 64
    assert engine.ask("account/test", {"config": other, "password": server.password})["imap"]["code"] == "certificate"
    assert server.logins == 0
    good = engine.ask("account/test", {"config": config(server), "password": server.password})
    assert good["imap"]["ok"] and good["smtp"]["ok"], good
    wrong = engine.ask("account/test", {"config": config(server), "password": "wrong"})
    assert wrong["imap"]["code"] == wrong["smtp"]["code"] == "login", wrong
    plain = config(server)
    for part in ("imap", "smtp"):
        plain[part].update(security="none", host="192.0.2.1")
    refused = engine.ask("account/test", {"config": plain, "password": "x"})
    assert refused["imap"]["code"] == refused["smtp"]["code"] == "insecure", refused
    # A wrong password is tried once, not again and again.
    server.logins = 0
    engine.ask("account/save", {"config": config(server), "password": "wrong"})
    until(lambda: engine.status.get("state") == "error")
    assert engine.status["code"] == "login"
    time.sleep(1)
    assert server.logins == 1
    server.logins = 0
    server.add("INBOX", "x")
    engine.ask("mails/change", {"changes": [{"id": 1, "unread": False}]})
    time.sleep(0.5)
    assert server.logins == 0, "tried a wrong password without being asked"
    engine.ask("sync/now")
    until(lambda: server.logins == 1, 5)
    engine.close()


def account_of(engine):
    return engine.ask("app/load")["accounts"][0]["id"]


def folder_life(folder, prefix, delimiter, features):
    server, engine = setup(folder, prefix=prefix, delimiter=delimiter, features=features)
    path = lambda name: prefix + name.replace("/", delimiter)
    for i in range(3):
        server.add(path("Klanten/N&AOk-on"), f"Neon {i}")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    assert {"INBOX", "Trash", "Klanten/Néon"} <= set(engine.folders), engine.folders
    account = account_of(engine)
    ask = lambda what, ok=True, /, **more: engine.ask("folder/" + what, {"account": account, **more}, ok)

    top = ask("create", name=" Plannen & zo ✨ ")["id"]
    assert engine.folders["Plannen & zo ✨"] == top and path("Plannen &- zo &Jyg-") in server.folders, (top, engine.folders)
    below = ask("create", name="Diep", parent=top)["id"]
    assert engine.folders["Plannen & zo ✨/Diep"] == below
    assert ask("create", False, name="plannen & zo ✨")["code"] == "exists"
    for name in ("", "a/b", "a%", "a*", "a\r\nb", "x" * 101):
        assert ask("create", False, name=name)["code"] == "name", name
    assert ask("rename", False, id=engine.folders["Trash"], name="Weg")["code"] == "system"
    assert ask("rename", False, id=top, parent=below, name="x")["code"] == "name"
    assert ask("delete", False, id=engine.folders["INBOX"])["code"] == "system"

    # Moving a folder keeps the mails that are in it, without fetching them again.
    neon = engine.folders["Klanten/Néon"]
    before = {m["id"] for m in engine.inside("Klanten/Néon").values()}
    ask("rename", id=neon, parent=below, name="Licht")
    assert engine.folders["Plannen & zo ✨/Diep/Licht"] == neon
    assert {m["id"] for m in engine.inside("Plannen & zo ✨/Diep/Licht").values()} == before and len(before) == 3
    ask("rename", id=top, name="Plan")
    assert engine.folders["Plan/Diep/Licht"] == neon and len(engine.inside("Plan/Diep/Licht")) == 3

    # Deleting a folder puts everything below it in the trash.
    ask("delete", id=top)
    assert not [name for name in engine.folders if name.startswith("Plan")], engine.folders
    assert getattr(server, "deleted_with", 0) == 0, "mail was lost with its folder"
    assert len(server.folders[path("Trash")].mails) == 3
    engine.ask("sync/now")
    time.sleep(0.5)
    ready(engine)
    assert {m["id"] for m in engine.inside("Trash").values()} == before and len(engine.mails) == 3
    # The connection survived all those refusals.
    assert server.logins == 1
    engine.close()


def test_folders(folder):
    folder_life(folder, "", "/", "IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE")


def test_folders_with_prefix(folder):
    folder_life(folder, "INBOX.", ".", "IDLE MOVE UIDPLUS NAMESPACE SPECIAL-USE")


def deletion(folder, features):
    server, engine = setup(folder, features=features)
    server.add("Trash", "Gone")
    server.add("Trash", "Stays")
    server.add("INBOX", "Both")
    server.add("INBOX", "Safe")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    subjects = lambda box: sorted(m.headers.decode().split("Subject: ")[1].split("\r")[0] for m in server.folders[box].mails.values())
    # Only from the trash: anything else is ignored.
    engine.ask("mails/delete", {"ids": [engine.inside("INBOX")["Safe"]["id"], engine.inside("Trash")["Gone"]["id"]]})
    assert "Gone" not in engine.inside("Trash") and "Safe" in engine.inside("INBOX")
    until(lambda: subjects("Trash") == ["Stays"], 3)
    # Moved and deleted before the server heard of either.
    both = engine.inside("INBOX")["Both"]["id"]
    engine.ask("mails/change", {"changes": [{"id": both, "folder": engine.folders["Trash"]}]})
    engine.ask("mails/delete", {"ids": [both]})
    until(lambda: subjects("Trash") == ["Stays"] and subjects("INBOX") == ["Safe"], 3)
    server.refuse = {"UID STORE"}
    engine.ask("mails/delete", {"ids": [engine.inside("Trash")["Stays"]["id"]]})
    until(lambda: engine.refused == 1, 3)
    assert "Stays" in engine.inside("Trash")
    engine.ask("sync/now")
    time.sleep(0.5)
    assert sorted(m["subject"] for m in engine.mails.values()) == ["Safe", "Stays"]
    return server, engine


def test_copy(folder):
    server, engine = setup(folder)
    server.add("INBOX", "Twin", flags=("\\Seen",))
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    mail = engine.inside("INBOX")["Twin"]["id"]
    engine.ask("mails/copy", {"ids": [mail], "account": 1, "folder": engine.folders["Archive"]})
    until(lambda: "Twin" in engine.inside("Archive"), 3)
    assert "Twin" in engine.inside("INBOX") and engine.inside("Archive")["Twin"]["id"] != mail
    assert not engine.inside("Archive")["Twin"]["unread"]
    # Moved a moment ago: copied from where it is now.
    engine.ask("mails/change", {"changes": [{"id": mail, "folder": engine.folders["Trash"]}]})
    engine.ask("mails/copy", {"ids": [mail], "account": 1, "folder": engine.folders["Sent"]})
    until(lambda: "Twin" in engine.inside("Sent"), 3)
    assert len(server.folders["Trash"].mails) == 1 and not server.folders["INBOX"].mails
    engine.close()


def test_delete(folder):
    deletion(folder, "IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE")[1].close()


def test_delete_without_uidplus(folder):
    server, engine = deletion(folder, "IDLE MOVE")
    # What another program marked must survive.
    server.refuse = set()
    server.add("Trash", "Marked elsewhere", flags=("\\Deleted",))
    engine.ask("mails/delete", {"ids": [engine.inside("Trash")["Stays"]["id"]]})
    until(lambda: all("\\Deleted" in m.flags for m in server.folders["Trash"].mails.values()), 3)
    time.sleep(0.3)
    assert len(server.folders["Trash"].mails) == 2 and "Stays" not in engine.inside("Trash")
    engine.close()


def test_labels(folder):
    server, engine = setup(folder)
    server.add("INBOX", "One", flags=("$Label1", "$Forwarded"))
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    one = lambda: engine.inside("INBOX")["One"]
    flags = lambda: {flag.lower() for flag in server.folders["INBOX"].mails[1].flags}
    assert one()["labels"] == "$forwarded $label1"
    loaded = engine.ask("app/load")
    assert len(loaded["categories"]) == 5 and loaded["focusSenders"] == []
    made = engine.ask("category/save", {"name": "Geld & zo) \r\nA1 LOGOUT", "color": "green"})[-1]
    assert not set(made["keyword"]) & set(' (){%*"\\\r\n'), made
    engine.ask("mails/change", {"changes": [{"id": one()["id"], "labels": f"$forwarded {made['keyword']} bad(one"}]})
    until(lambda: flags() == {"$forwarded", made["keyword"].lower()}, 3)
    server.flag("INBOX", 1, "$Label2")
    until(lambda: "$label2" in one()["labels"], 3)
    engine.ask("category/save", {"id": made["id"], "name": "Money", "color": "red"})
    changed = next(c for c in engine.ask("app/load")["categories"] if c["id"] == made["id"])
    assert changed["keyword"] == made["keyword"] and changed["name"] == "Money"
    assert len(engine.ask("category/remove", {"id": made["id"]})) == 5
    engine.ask("focus/set", {"address": "Ada@Example.org", "focused": False})
    assert [s["focused"] for s in engine.ask("app/load")["focusSenders"]] == [False]
    engine.close()


def test_local_labels(folder):
    """A server that keeps no labels: they stay on this computer."""
    server, engine = setup(folder, keywords=False)
    server.add("INBOX", "One")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    engine.ask("mails/change", {"changes": [{"id": engine.inside("INBOX")["One"]["id"], "labels": "$label3"}]})
    time.sleep(0.3)
    server.flag("INBOX", 1, "\\Seen")
    until(lambda: not engine.inside("INBOX")["One"]["unread"], 3)
    engine.close()
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    until(lambda: engine.loaded and engine.folders)
    assert engine.inside("INBOX")["One"]["labels"] == "$label3" and "$label3" not in server.folders["INBOX"].mails[1].flags
    engine.close()


def conversation(server):
    server.add("INBOX", "Plan", message_id="<a@x>")
    server.add("Sent", "Re: Plan", message_id="<b@x>", extra="In-Reply-To: <a@x>\r\n")
    server.add("INBOX", "Re: Re: Plan", message_id="<c@x>", extra="References: <a@x>\r\n <b@x>\r\n")
    server.add("INBOX", "Plan", message_id="<other@x>")
    server.add("INBOX", "Sale", "Shop <no-reply@shop.example>", message_id="<sale@x>")
    server.add("INBOX", "News", message_id="<news@x>", extra="List-Unsubscribe: <https://x.example>\r\n")


def check_conversation(engine):
    by = {m["subject"]: m for m in engine.mails.values() if m["subject"] != "Plan"}
    plans = [m["thread"] for m in engine.mails.values() if m["subject"] == "Plan"]
    assert by["Re: Plan"]["thread"] == by["Re: Re: Plan"]["thread"] != 0
    assert plans.count(by["Re: Plan"]["thread"]) == 1 and len(set(plans)) == 2, "the same subject is not the same conversation"
    assert {m["subject"] for m in engine.mails.values() if m["bulk"]} == {"Sale", "News"}


def test_conversations(folder):
    server, engine = setup(folder)
    conversation(server)
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    check_conversation(engine)
    # A mail that joins two conversations.
    server.add("INBOX", "Joins", message_id="<j@x>", extra="References: <c@x> <other@x>\r\n")
    until(lambda: "Joins" in engine.inside("INBOX"), 3)
    time.sleep(0.1)
    assert len({m["thread"] for m in engine.mails.values() if m["subject"] in ("Plan", "Re: Plan", "Re: Re: Plan", "Joins")}) == 1
    engine.close()


def test_upgrade(folder):
    """A database of the first version keeps everything and gets its conversations."""
    server, engine = setup(folder)
    conversation(server)
    server.add("INBOX", "Labelled", flags=("$Label4",))
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    pinned = engine.inside("INBOX")["Sale"]["id"]
    engine.ask("mails/change", {"changes": [{"id": pinned, "pinned": True}]})
    ids = {m["id"]: m["subject"] for m in engine.mails.values()}
    engine.close()
    database = sqlite3.connect(folder / "mail.db", isolation_level=None)
    for name in ("mails_thread", "mails_pending", "mails_snoozed", "mails_message"):
        database.execute(f"DROP INDEX {name}")
    for name in ("refs", "labels", "server_labels", "thread", "bulk", "deleted", "snoozed", "mentioned"):
        database.execute(f"ALTER TABLE mails DROP COLUMN {name}")
    database.execute("ALTER TABLE folders DROP COLUMN delimiter")
    for name in ("receipts", "inference_state", "inference", "alarms", "lists", "verdicts", "ignored", "replied", "box_seen", "box_mails", "box_folders", "headers", "outbox_files", "outbox", "snippets", "people", "threads", "categories", "focus_senders", "items", "collections"):
        database.execute(f"DROP TABLE {name}")
    database.execute("CREATE INDEX mails_pending ON mails(account) WHERE folder <> server_folder")
    database.execute("PRAGMA user_version = 1")
    database.close()
    log = len(server.log)
    engine = Engine(str(folder / "mail.db"))
    assert len(engine.ask("app/load")["categories"]) == 5
    until(lambda: engine.loaded)
    ready(engine)
    until(lambda: all(m["thread"] for m in engine.mails.values()), 5)
    assert {m["id"]: m["subject"] for m in engine.mails.values()} == ids and engine.mails[pinned]["pinned"]
    check_conversation(engine)
    assert engine.inside("INBOX")["Labelled"]["labels"] == "$label4"
    assert not [line for line in server.log[log:] if "BODYSTRUCTURE" in line], "fetched everything again"
    engine.close()


def test_many(folder):
    server, engine = setup(folder)
    for i in range(50000):
        server.add("INBOX", f"Mail {i}", date=time.time() - 4e6 - i, text="x")
    engine.ask("app/load")
    began = time.time()
    engine.ask("account/save", {"config": config(server), "password": server.password})
    until(lambda: engine.mails, 20)
    first = time.time() - began
    until(lambda: engine.status.get("state") == "ready", 100)
    print(f"  50,000 mails: first after {first:.1f} s, all after {time.time() - began:.1f} s")
    began = time.time()
    assert engine.ask("mails/search", {"text": "mail 4999"})
    print(f"  search {1000 * (time.time() - began):.0f} ms")
    engine.close()
    began = time.time()
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    until(lambda: engine.loaded)
    print(f"  start with 50,000 mails: {time.time() - began:.1f} s")
    engine.close()


def draft(engine, server, subject, **more):
    content = {"account": account_of(engine), "from": {"name": "Ada Löve", "address": server.user}, "to": [{"name": "Bob", "address": "bob@example.org"}],
               "cc": [], "bcc": [], "subject": subject, "html": "<p>Hello</p>", "text": "Hello\n.dot", "plain": False, **more}
    return engine.ask("outbox/save", {"id": 0, "content": content})["id"]


def test_send(folder):
    import email
    import email.policy

    server, engine = setup(folder)
    uid = server.add("INBOX", "Question", message_id="<q@example.org>")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    question = engine.inside("INBOX")["Question"]["id"]
    picture = "data:image/png;base64," + base64.b64encode(PIXEL_DATA).decode()
    one = draft(engine, server, "Ré: Question", html=f'<p>Hello</p><img src="{picture}">', bcc=[{"name": "", "address": "secret@example.org"}],
                inReplyTo="<q@example.org>", references="<q@example.org>", answers=question, how="reply", priority="high", sensitivity="Private", receipt=True, delivery=True)
    listed = engine.ask("outbox/addFile", {"id": one, "name": "bijlage é.pdf", "type": "", "data": base64.b64encode(b"%PDF\0\xff").decode()})
    assert listed[0]["size"] == 6 and listed[0]["name"] == "bijlage é.pdf"
    engine.ask("outbox/close", {"id": one})
    drafts = server.folders["Drafts"].mails
    until(lambda: len(drafts) == 1 and engine.outbox[0]["onServer"])
    assert b"secret@example.org" in next(iter(drafts.values())).raw
    engine.ask("outbox/save", {"id": one, "content": {**engine.ask("outbox/open", {"id": one})["content"], "subject": "Ré: Question 2"}})
    engine.ask("outbox/close", {"id": one})
    until(lambda: engine.outbox[0]["onServer"])
    assert len(drafts) == 1

    engine.ask("outbox/send", {"id": one})
    until(lambda: not engine.outbox)
    (sender, to, data), = server.sent
    assert len(to) == 2 and "NOTIFY" in to[0] and b"secret" not in data
    mail = email.message_from_bytes(data, policy=email.policy.default)
    assert mail["Subject"] == "Ré: Question 2" and mail["In-Reply-To"] == "<q@example.org>" and "User-Agent" not in mail and mail["Sensitivity"] == "Private"
    assert mail["From"].addresses[0].display_name == "Ada Löve"
    assert mail["Disposition-Notification-To"] and mail["X-Priority"]
    files = [p for p in mail.walk() if p.get_filename() == "bijlage é.pdf"]
    assert files[0].get_content() == b"%PDF\0\xff"
    inside = [p for p in mail.walk() if p.get_content_type() == "image/png"]
    assert inside[0].get_content() == PIXEL_DATA and "cid:" + inside[0]["Content-ID"].strip("<>") in mail.get_body(("html",)).get_content()
    assert ".dot" in mail.get_body(("plain",)).get_content()
    sent = until(lambda: list(server.folders["Sent"].mails.values()))
    assert b"secret@example.org" in sent[0].raw and not drafts
    until(lambda: "\\Answered" in server.folders["INBOX"].mails[uid].flags)
    until(lambda: engine.inside("Sent"))
    assert [p["address"] for p in engine.ask("people/suggest", {"text": "bo"})] == ["bob@example.org"]
    assert "ada@example.org" in [p["address"] for p in engine.ask("people/suggest", {"text": "ada"})]

    # Undo, later, a refusal and an address that is none.
    two = draft(engine, server, "Second")
    engine.ask("outbox/send", {"id": two, "at": int(time.time() * 1000) + 600})
    engine.ask("outbox/stop", {"id": two})
    time.sleep(0.9)
    assert len(server.sent) == 1 and engine.outbox[0]["state"] == "draft"
    engine.ask("outbox/send", {"id": two, "at": int(time.time() * 1000) + 300})
    assert engine.outbox[0]["state"] == "waiting"
    until(lambda: len(server.sent) == 2)
    until(lambda: not engine.outbox)
    server.say["bob@example.org"] = "550 nobody here"
    three = draft(engine, server, "Third")
    engine.ask("outbox/send", {"id": three})
    until(lambda: engine.outbox and engine.outbox[0]["state"] == "failed")
    assert engine.outbox[0]["error"] == "recipient" and "nobody here" in engine.outbox[0]["detail"] and len(server.sent) == 2
    server.say["bob@example.org"] = "451 later"
    engine.ask("outbox/send", {"id": three})
    until(lambda: engine.outbox[0]["error"] == "busy")
    assert engine.outbox[0]["state"] == "waiting" and engine.outbox[0]["due"] > time.time() * 1000 + 20000
    engine.ask("outbox/remove", {"id": three})
    server.say = {"DATA": "hang up"}
    four = draft(engine, server, "Fourth")
    engine.ask("outbox/send", {"id": four})
    until(lambda: engine.outbox[0]["state"] == "failed")
    assert engine.outbox[0]["error"] == "unsure"
    engine.ask("outbox/save", {"id": four, "content": {**engine.ask("outbox/open", {"id": four})["content"], "to": [{"name": "", "address": "a b@x\r\nBcc: y"}]}})
    assert engine.ask("outbox/send", {"id": four}, ok=False)["code"] == "recipient"

    # A draft from elsewhere.
    server.keep("Drafts", b"From: ada@localhost\r\nTo: Eve <eve@example.org>\r\nBcc: x@example.org\r\nSubject: Elsewhere\r\nMessage-ID: <e@x>\r\n\r\nText here\r\n", {"\\Draft"})
    engine.ask("sync/now")
    mail = until(lambda: engine.inside("Drafts").get("Elsewhere"))
    opened = engine.ask("outbox/edit", {"mail": mail["id"]})
    assert opened["content"]["bcc"][0]["address"] == "x@example.org" and "Text here" in opened["content"]["text"] and opened["content"]["plain"]
    assert engine.ask("outbox/edit", {"mail": mail["id"]})["id"] == opened["id"]
    attached = engine.ask("outbox/attachMail", {"id": opened["id"], "mail": question})
    assert attached[-1]["name"] == "Question.eml" and attached[-1]["size"] > 100
    engine.ask("snippet/save", {"id": 0, "kind": "signature", "name": "Work", "subject": "", "html": "<b>Ada</b>"})
    assert engine.ask("snippet/list")[0]["name"] == "Work"
    engine.close()


def planned(engine, days=30, own=False):
    now = int(time.time() * 1000)
    all = engine.ask("planner/load", {"from": now - 86400_000, "to": now + days * 86400_000})
    if own: return all
    all["collections"] = [c for c in all["collections"] if c["account"]] # the ones on this computer are always there
    return all


def collection(engine, kind, service):
    return next(c["id"] for c in planned(engine, own=True)["collections"] if c["kind"] == kind and c["service"] == service)


def planner_ready(engine, state="ready"):
    until(lambda: engine.planner.get("state") == state)


def test_dav(folder):
    server, engine = setup(folder)
    dav = Dav(server.user, server.password)
    where = {"parts": ["calendar", "contacts", "tasks"], "caldav": dav.url, "carddav": dav.url}
    save = {"config": config(server, **where), "password": server.password}
    tested = engine.ask("account/test", save)
    assert tested["dav"]["ok"], tested
    assert engine.ask("account/test", {**save, "davPassword": "wrong"})["dav"]["code"] == "login"
    account = engine.ask("account/save", save)["id"]
    planner_ready(engine)
    all = planned(engine)
    assert sorted((c["kind"], c["name"]) for c in all["collections"]) == [
        ("calendar", "Work & play"), ("contacts", "Friends"), ("tasks", "Chores")], all["collections"]
    assert [e["title"] for e in all["events"]].count("Stand-up") == 5, all["events"]
    assert [e for e in all["events"] if e["title"] == "Holiday" and e["allDay"] and e["end"] - e["start"] in (82800_000, 86400_000, 90000_000)]
    assert [(t["title"], t["done"]) for t in all["tasks"]] == [("Buy milk", False)]
    assert all["contacts"][0]["name"] == "Zoë Test" and all["contacts"][0]["emails"] == ["zoe@example.org"]

    # Nothing changed: nothing is fetched. One change: only that one.
    dav.log.clear()
    engine.ask("sync/now")
    until(lambda: dav.log.count("PROPFIND 1") >= 3)
    planner_ready(engine)
    assert "REPORT" not in dav.log
    dav.change("/cal/work/", "holiday.ics", None)
    dav.change("/cal/work/", "new.ics", dav.event("New one", 2))
    engine.ask("sync/now")
    until(lambda: "New one" in [e["title"] for e in planned(engine)["events"]])
    assert "Holiday" not in [e["title"] for e in planned(engine)["events"]] and dav.fetched[-1] == ["/cal/work/new.ics"]

    # A broken item or a failing part does not keep the rest away.
    dav.change("/cal/work/", "broken.ics", "nonsense")
    dav.change("/cal/work/", "after.ics", dav.event("After the broken one", 3))
    dav.refuse.add("/card/")
    engine.ask("sync/now")
    until(lambda: "After the broken one" in [e["title"] for e in planned(engine)["events"]])
    planner_ready(engine, "error")
    assert [(p["kind"], p["code"]) for p in engine.planner["problems"]] == [("contacts", "denied")]
    assert len(planned(engine)["contacts"]) == 1, "what was there stays"

    # Another computer never gets the password.
    dav.refuse.clear()
    dav.move = "https://example.invalid/"
    dav.requests = 0
    engine.ask("sync/now")
    until(lambda: dav.requests and engine.planner["state"] == "error" and "example.invalid" in str(engine.planner))
    dav.move = None

    # Switched off: gone here, still on the server.
    where["parts"] = ["tasks"]
    engine.ask("account/save", {"id": account, "config": config(server, **where)})
    planner_ready(engine)
    assert {c["kind"] for c in planned(engine)["collections"]} == {"tasks"} and planned(engine)["events"] == []
    # A refused password is not tried again and again.
    dav.password = "changed"
    dav.log.clear()
    engine.ask("sync/now")
    planner_ready(engine, "error")
    time.sleep(0.5)
    assert engine.planner["problems"][0]["code"] == "login" and len(dav.log) <= 2, dav.log
    engine.ask("account/remove", {"id": account})
    assert planned(engine)["collections"] == []
    engine.close()


def moment(days, hours=0):
    return (int(time.time()) // 3600 * 3600 + days * 86400 + hours * 3600) * 1000


def event(title, start, **more):
    return {"title": title, "start": start, "end": start + 3600_000, **more}


def titles(engine):
    return [e["title"] for e in planned(engine, own=True)["events"]]


def test_local_planner(folder):
    """No account at all: calendar, contacts and tasks still work, on this computer."""
    engine = Engine(str(folder / "mail.db"))
    calendar, people, todo = (collection(engine, kind, "local") for kind in ("calendar", "contacts", "tasks"))
    start = moment(2)
    made = engine.ask("planner/save", {"collection": calendar, "event": event("Daily", start, rule="FREQ=DAILY;COUNT=4", text="Notes", place="Here", zone="Europe/Amsterdam")})["id"]
    assert titles(engine).count("Daily") == 4
    days = [e for e in planned(engine, own=True)["events"]]
    assert engine.ask("planner/item", {"id": made, "at": days[1]["at"]})["text"] == "Notes"
    # One different, one gone, then all.
    engine.ask("planner/save", {"collection": calendar, "id": made, "at": days[1]["at"], "scope": "one", "event": event("Other", days[1]["start"] + 3600_000)})
    engine.ask("planner/remove", {"id": made, "at": days[2]["at"], "scope": "one"})
    assert sorted(titles(engine)) == ["Daily", "Daily", "Other"], titles(engine)
    whole = engine.ask("planner/item", {"id": made, "at": 0})
    engine.ask("planner/save", {"collection": calendar, "id": made, "scope": "all", "event": {**whole, "title": "Renamed"}})
    assert titles(engine).count("Renamed") == 2, titles(engine)

    # Out to a file and back in: the same, and not twice.
    out = engine.ask("planner/export", {"collection": calendar})
    assert out["extension"] == "ics" and out["data"].count("BEGIN:VCALENDAR") == 1
    second = engine.ask("planner/collection", {"kind": "calendar", "name": "Second", "color": "#00ff00"})["id"]
    assert engine.ask("planner/import", {"collection": second, "data": out["data"]})["id"] == 1
    assert engine.ask("planner/import", {"collection": second, "data": out["data"]})["id"] == 0
    assert titles(engine).count("Renamed") == 4
    engine.ask("planner/collection", {"id": second, "kind": "calendar", "remove": True})
    engine.ask("planner/import", {"collection": calendar, "data": "nonsense"}, ok=False)

    one = engine.ask("planner/save", {"collection": people, "contact": {"name": "Ada; L", "emails": ["ada@example.org"], "phones": ["+31 6"], "groups": ["Friends"], "note": "=1+1"}})["id"]
    table = engine.ask("planner/export", {"collection": people, "csv": True})["data"]
    assert '"Ada; L"' in table and "'=1+1" in table, table
    engine.ask("planner/remove", {"id": one})
    assert engine.ask("planner/import", {"collection": people, "data": "First Name;Last Name;E-mail Address;Mobile Phone\r\nBob;\"de \"\"B\"\"\";bob@example.org;06\r\n"})["id"] == 1
    bob = planned(engine, own=True)["contacts"]
    assert [(c["name"], c["emails"], c["phones"]) for c in bob] == [('Bob de "B"', ["bob@example.org"], ["06"])], bob

    task = engine.ask("planner/save", {"collection": todo, "task": {"title": "Water plants", "due": moment(0), "rule": "FREQ=WEEKLY"}})["id"]
    engine.ask("planner/save", {"collection": todo, "id": task, "task": {"title": "Water plants", "due": moment(0), "rule": "FREQ=WEEKLY", "starred": True}})
    assert [(t["starred"], t["rule"]) for t in planned(engine, own=True)["tasks"]] == [(True, "FREQ=WEEKLY")]

    # A reminder comes, can be put off and stays away once dismissed.
    soon = int(time.time()) * 1000 + 300_000
    alarm = engine.ask("planner/save", {"collection": calendar, "event": event("Soon", soon, alarm=10)})["id"]
    shown = lambda: [e["title"] for e in engine.ask("planner/reminders")["items"]]
    until(lambda: shown() == ["Soon"])
    engine.ask("planner/snooze", {"id": alarm, "at": soon, "until": int(time.time() * 1000) + 1500})
    until(lambda: shown() == [])
    until(lambda: shown() == ["Soon"])
    engine.ask("planner/snooze", {"id": alarm, "at": soon, "until": 0})
    until(lambda: shown() == [])

    # A calendar behind a link: read only, and followed.
    from web_server import serve
    feed = {"/a.ics": Dav.event("From the web", 2)}
    link = serve(lambda method, path, headers, body: (302, {"Location": "/a.ics"}, "") if path == "/" else (200, {}, feed[path]))
    web = engine.ask("planner/subscribe", {"url": link, "name": "Web"})["id"]
    assert "From the web" in titles(engine)
    engine.ask("planner/save", {"collection": web, "event": event("No", start)}, ok=False)
    feed["/a.ics"] = Dav.event("Another", 2)
    engine.ask("sync/now")
    until(lambda: "Another" in titles(engine) and "From the web" not in titles(engine))
    feed["/a.ics"] = "<html>"
    assert engine.ask("planner/subscribe", {"url": link}, ok=False)["code"] == "format"
    engine.close()


def test_dav_writing(folder):
    server, engine = setup(folder)
    dav = Dav(server.user, server.password)
    account = engine.ask("account/save", {"config": config(server, parts=["calendar", "contacts", "tasks"], caldav=dav.url, carddav=dav.url), "password": server.password})["id"]
    planner_ready(engine)
    calendar, people, todo = (collection(engine, kind, "dav") for kind in ("calendar", "contacts", "tasks"))
    words = {"subject": "Invitation: Party", "cancelled": "Cancelled: Party", "text": "When: tomorrow"}
    guests = [{"address": "bob@example.org", "name": "Bob"}]
    made = engine.ask("planner/save", {"collection": calendar, "event": event("Party", moment(3), people=guests), "words": words})["id"]
    stored = lambda: "".join(dav.boxes["/cal/work/"][2].values())
    assert made and "SUMMARY:Party" in stored() and "bob@example.org" in stored()
    # The server does not invite, so the app does, in the form other mail programs understand.
    until(lambda: len(server.sent) == 1)
    letter = email.message_from_bytes(server.sent[0][2], policy=email.policy.default)
    part = next(p for p in letter.walk() if p.get_content_type() == "text/calendar")
    assert part.get_param("method") == "REQUEST" and "METHOD:REQUEST" in part.get_content() and letter["To"].addresses[0].addr_spec == "bob@example.org"
    # Bob answers by mail; someone else cannot answer for Bob.
    uid = re.search(r"UID:(\S+)", part.get_content())[1]
    def reply(sender, status):
        body = (f"BEGIN:VCALENDAR\r\nVERSION:2.0\r\nMETHOD:REPLY\r\nBEGIN:VEVENT\r\nUID:{uid}\r\nDTSTART:20300101T100000Z\r\nORGANIZER:mailto:{server.user}\r\n"
                f"ATTENDEE;PARTSTAT={status}:mailto:bob@example.org\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n")
        return invite(sender, "Answer " + status, "REPLY", body)
    server.keep("INBOX", reply("eve@example.org", "DECLINED"))
    server.keep("INBOX", reply("bob@example.org", "ACCEPTED"))
    until(lambda: {"Answer DECLINED", "Answer ACCEPTED"} <= set(engine.inside("INBOX")))
    engine.ask("planner/invitation", {"mail": engine.inside("INBOX")["Answer DECLINED"]["id"]})
    time.sleep(0.5)
    assert "PARTSTAT=DECLINED" not in stored()
    engine.ask("planner/invitation", {"mail": engine.inside("INBOX")["Answer ACCEPTED"]["id"]})
    until(lambda: "PARTSTAT=ACCEPTED" in stored().replace("\r\n ", ""))

    # Changed on both sides: nothing is overwritten.
    name = next(n for n, d in dav.boxes["/cal/work/"][2].items() if "Party" in d)
    planner_ready(engine)
    dav.change("/cal/work/", name, dav.boxes["/cal/work/"][2][name].replace("SUMMARY:Party", "SUMMARY:Elsewhere"))
    assert engine.ask("planner/save", {"collection": calendar, "id": made, "event": event("Mine", moment(3))}, ok=False)["code"] == "changed"
    until(lambda: "Elsewhere" in titles(engine))
    engine.ask("planner/remove", {"id": made, "words": words})
    until(lambda: len(server.sent) == 2)
    assert b"METHOD:CANCEL" in email.message_from_bytes(server.sent[1][2]).get_payload()[1].get_payload(decode=True)
    assert "Elsewhere" not in stored()

    # An invitation from someone else.
    server.keep("INBOX", invite("bob@example.org", "Come", "REQUEST", Dav.event("Lunch", 5, f"ORGANIZER:mailto:bob@example.org\r\nATTENDEE:mailto:{server.user}\r\n").replace(
        "VERSION:2.0", "VERSION:2.0\r\nMETHOD:REQUEST")))
    until(lambda: "Come" in engine.inside("INBOX"))
    mail = engine.inside("INBOX")["Come"]["id"]
    seen = engine.ask("planner/invitation", {"mail": mail})
    assert (seen["method"], seen["event"]["title"], seen["status"], seen["item"]) == ("REQUEST", "Lunch", "needs-action", 0), seen
    engine.ask("planner/accept", {"mail": mail, "status": "accepted", "collection": calendar})
    until(lambda: len(server.sent) == 3)
    assert b"PARTSTAT=ACCEPTED" in email.message_from_bytes(server.sent[2][2]).get_payload()[1].get_payload(decode=True).replace(b"\r\n ", b"")
    assert engine.ask("planner/invitation", {"mail": mail})["status"] == "accepted"

    one = engine.ask("planner/save", {"collection": people, "contact": {"name": "Cas", "emails": ["cas@example.org"]}})["id"]
    engine.ask("planner/save", {"collection": people, "id": one, "contact": {"name": "Cas C", "emails": ["cas@example.org"]}})
    assert "FN:Cas C" in "".join(dav.boxes["/card/friends/"][2].values())
    task = engine.ask("planner/save", {"collection": todo, "task": {"title": "New task"}})["id"]
    engine.ask("planner/save", {"collection": todo, "id": task, "task": {"title": "New task", "done": True}})
    assert "STATUS:COMPLETED" in "".join(dav.boxes["/cal/chores/"][2].values())
    engine.ask("planner/collection", {"account": account, "kind": "calendar", "name": "Fresh"})
    until(lambda: "Fresh" in [c["name"] for c in planned(engine)["collections"]])
    engine.ask("planner/remove", {"id": task})
    assert "New task" not in "".join(dav.boxes["/cal/chores/"][2].values())
    engine.close()


def invite(sender, subject, method, calendar):
    message = email.message.EmailMessage()
    message["From"], message["To"], message["Subject"], message["Message-ID"] = sender, "ada@localhost", subject, f"<{subject.replace(' ', '')}@example.org>"
    message.set_content("You are invited")
    message.add_alternative(calendar.encode(), "text", "calendar", params={"method": method})
    return message.as_bytes()


def sign_in(folder, name):
    provider = Provider(name)
    server = Server("ada@localhost", "", token=lambda: provider.good.get("mail"),
                    features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE AUTH=XOAUTH2" + (" X-GM-EXT-1" if name == "google" else ""))
    engine = Engine(str(folder / "mail.db"))
    server.add("INBOX", "Hello")
    signing = {"provider": name, "client": "the-client", "test": provider.url}
    parts = ["calendar", "contacts", "tasks"]
    asking = {"config": {**config(server), "signIn": signing, "parts": parts}, "secret": "client-secret" if name == "google" else "", "address": server.user}

    # Walked away from, refused, and then done.
    engine.process.stdin.write(f"account/signin {json.dumps(asking)}\n"); engine.process.stdin.flush()
    engine.browse.get(timeout=10)
    engine.process.stdin.write("account/signin/cancel {}\n"); engine.process.stdin.flush()
    answers = dict((n, (k, d)) for k, n, d in (engine.answers.get(timeout=5) for _ in range(2)))
    assert answers["account/signin"][0] == "fail" and answers["account/signin"][1]["code"] == "cancelled", answers
    result = []
    for allow in (False, True):
        user = threading.Thread(target=lambda: result.append(browser(engine.browse.get(timeout=10), allow)))
        user.start()
        signed = engine.ask("account/signin", asking, ok=allow)
        user.join()
    assert signed["address"] == server.user and signed["name"] == "Ada", signed
    assert "refresh" not in json.dumps(signed) and "secret" not in json.dumps(signed)
    scopes = result[-1]["scope"]
    assert ("Calendars.ReadWrite" in scopes or "auth/calendar" in scopes) and "Mail." not in scopes.replace("graph.microsoft.com/Mail.ReadBasic", "") and result[-1]["code_challenge_method"] == "S256" and "client-secret" not in str(result)

    save = {"config": asking["config"], "signIn": signed["handle"]}
    tested = engine.ask("account/test", save)
    assert tested["imap"]["ok"] and tested["smtp"]["ok"], tested
    account = engine.ask("account/save", save)["id"]
    ready(engine)
    planner_ready(engine)
    assert "Hello" in engine.inside("INBOX")
    all = planned(engine)
    assert sorted(c["kind"] for c in all["collections"]) == ["calendar"] + ["contacts"] * (2 if name == "microsoft" else 1) + ["tasks"]
    assert [(e["title"], e["allDay"]) for e in all["events"]] == [("Meeting", False), ("Day off", True)], all["events"]
    assert all["events"][0]["start"] == provider.meeting
    local = time.localtime(all["events"][1]["start"] / 1000)
    assert (local.tm_hour, local.tm_min) == (0, 0) and time.strftime("%Y-%m-%d", local) == provider.day_off
    assert [(t["title"], t["done"], time.strftime("%Y-%m-%d", time.localtime(t["due"] / 1000))) for t in all["tasks"]] == [
        ("Call Bob", False, provider.day_off)]
    assert [(c["name"], c["company"], c["emails"], c["phones"]) for c in all["contacts"]] == [("Bob", "Bob Inc", ["bob@example.org"], ["+31 6"])]
    assert provider.pages > 1, "the second page was not read"

    # Changing: only what is different goes to the service.
    now = lambda: planned(engine)
    calendar, people, todo = (next(c["id"] for c in all["collections"] if c["kind"] == kind) for kind in ("calendar", "contacts", "tasks"))
    meeting = all["events"][0]
    engine.ask("planner/save", {"collection": calendar, "id": meeting["id"], "event": {**meeting, "title": "Moved", "start": meeting["start"] + 3600_000, "end": meeting["start"] + 7200_000}})
    assert provider.writes[-1][0] == "PATCH" and "Moved" in str(provider.writes[-1][3]) and "attendees" not in provider.writes[-1][3], provider.writes[-1]
    until(lambda: ("Moved", meeting["start"] + 3600_000) in [(e["title"], e["start"]) for e in now()["events"]])
    engine.ask("planner/save", {"collection": calendar, "event": event("Fresh", moment(3), people=[{"address": "bob@example.org", "name": "Bob"}], online=True)})
    sent = provider.writes[-1]
    assert sent[0] == "POST" and "bob@example.org" in str(sent[3]) and (name == "microsoft" or sent[2].get("sendUpdates") == "all"), sent
    until(lambda: "Fresh" in titles(engine))
    engine.ask("planner/remove", {"id": next(e["id"] for e in now()["events"] if e["title"] == "Fresh")})
    until(lambda: "Fresh" not in titles(engine) and not [e for e in provider.events if "Fresh" in str(e)])
    task = now()["tasks"][0]
    engine.ask("planner/save", {"collection": todo, "id": task["id"], "task": {**task, "done": True}})
    assert provider.tasks[0]["status"] == "completed", provider.tasks
    engine.ask("planner/save", {"collection": people, "contact": {"name": "Dee Dee", "emails": ["dee@example.org"], "phones": [], "company": "D"}})
    until(lambda: "Dee Dee" in [c["name"] for c in now()["contacts"]] or name == "google")
    assert "dee@example.org" in str(provider.contacts[-1])
    busy = engine.ask("planner/busy", {"account": account, "addresses": ["bob@example.org"], "from": moment(4), "to": moment(7)})["items"]
    assert busy[0]["known"] and len(busy[0]["times"]) == 1, busy
    assert engine.ask("planner/search", {"account": account, "text": "ca"})["items"][0]["address"] == "cas@example.org"
    engine.ask("planner/absence", {"account": account, "text": "Away", "from": moment(1), "until": moment(3)})
    assert "Away" in str(provider.writes[-1][3])
    if name == "google":
        assert engine.ask("planner/senders", {"account": account})["items"] == [{"id": "info@example.org", "name": "Info"}]
        known = engine.ask("planner/filters", {"account": account})
        assert known["labels"] == [{"id": "L1", "name": "News"}] and known["filters"][0]["remove"] == ["INBOX"], known
        engine.ask("planner/filterAdd", {"account": account, "subject": "Invoice", "attachment": True, "add": ["STARRED"], "remove": []})
        assert provider.filters[-1] == {"id": "f/2", "criteria": {"subject": "Invoice", "hasAttachment": True}, "action": {"addLabelIds": ["STARRED"]}}, provider.filters
        engine.ask("planner/filterAdd", {"account": account, "add": ["TRASH"], "remove": []}, ok=False)  # would hold for all mail
        engine.ask("planner/filterRemove", {"account": account, "id": "f/1"})
        assert [one["id"] for one in provider.filters] == ["f/2"]
    else:  # not chosen, so not asked for
        assert engine.ask("planner/rooms", {"account": account}, ok=False)["code"] == "denied" and "rooms" not in provider.good

    # Withdrawn tokens are renewed without the user noticing, and the new refresh token is kept.
    provider.withdraw()
    provider.events.pop()
    server.drop()
    engine.ask("sync/now")
    until(lambda: len(planned(engine)["events"]) == 1)
    until(lambda: server.logins >= 3 and engine.status["state"] == "ready")
    engine.close()
    assert provider.refresh.encode() not in (folder / "mail.db").read_bytes() and b"client-secret" not in (folder / "mail.db").read_bytes()
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    ready(engine)
    planner_ready(engine)

    # The user withdrew access: say so, and do not keep asking.
    provider.withdraw(for_good=True)
    server.drop()
    engine.ask("sync/now")
    planner_ready(engine, "error")
    assert engine.planner["problems"][0]["code"] == "login"
    until(lambda: engine.status.get("code") == "login", 20)
    engine.ask("account/remove", {"id": account})
    engine.close()


def test_microsoft(folder):
    sign_in(folder, "microsoft")


def test_microsoft_extras(folder):
    """Recalling mail and the list of rooms, each with a permission of its own."""
    provider = Provider("microsoft")
    server = Server("ada@localhost", "", token=lambda: provider.good.get("mail"), features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE AUTH=XOAUTH2")
    engine = Engine(str(folder / "mail.db"))
    server.add("INBOX", "Oops", message_id="<o'ops@x>")
    server.add("INBOX", "Elsewhere", message_id="<elsewhere@x>")
    provider.sent = {"<o''ops@x>": "AA/1="}
    asking = {"config": {**config(server), "signIn": {"provider": "microsoft", "client": "the-client", "test": provider.url}, "parts": ["recall", "rooms"]},
              "secret": "", "address": server.user}
    asked = []
    user = threading.Thread(target=lambda: asked.append(browser(engine.browse.get(timeout=10), True)))
    user.start()
    signed = engine.ask("account/signin", asking)
    user.join()
    assert "graph.microsoft.com/Mail.ReadWrite" in asked[0]["scope"] and "Place.Read.All" in asked[0]["scope"]
    account = engine.ask("account/save", {"config": asking["config"], "signIn": signed["handle"]})["id"]
    ready(engine)
    mails = engine.inside("INBOX")
    engine.ask("planner/recall", {"mail": mails["Oops"]["id"]})
    assert provider.recalled == ["AA/1="]
    assert engine.ask("planner/recall", {"mail": mails["Elsewhere"]["id"]}, ok=False)["code"] == "gone" and len(provider.recalled) == 1
    assert engine.ask("planner/rooms", {"account": account})["items"] == [
        {"name": "Attic", "address": "attic@example.org", "building": "", "seats": 0},
        {"name": "Cellar", "address": "cellar@example.org", "building": "Main", "seats": 8}]
    engine.close()


def test_microsoft_sorting(folder):
    """Focused and Other come from Microsoft, and nothing else suffers without that permission."""
    provider = Provider("microsoft")
    server = Server("ada@localhost", "", token=lambda: provider.good.get("mail"), features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE AUTH=XOAUTH2")
    engine = Engine(str(folder / "mail.db"))
    for name in ("One", "Two", "Three"):
        server.add("INBOX", name, message_id=f"<{name}@x>")
    place = lambda name, to, **more: {"id": "r" + name, "internetMessageId": f"<{name}@x>", "inferenceClassification": to, **more}
    provider.sorting = [place("One", "focused"), place("Two", "other"), place("Later", "other")]
    asking = {"config": {**config(server), "signIn": {"provider": "microsoft", "client": "the-client", "test": provider.url}, "parts": ["calendar"]},
              "secret": "", "address": server.user}
    user = threading.Thread(target=lambda: browser(engine.browse.get(timeout=10), True))
    user.start()
    signed = engine.ask("account/signin", asking)
    user.join()
    engine.ask("account/save", {"config": asking["config"], "signIn": signed["handle"]})
    ready(engine)
    planner_ready(engine)
    places = lambda: {name: mail["inference"] for name, mail in engine.inside("INBOX").items()}
    assert places() == {"One": 0, "Two": 0, "Three": 0} and planned(engine)["events"] and not provider.sorting_asked

    # Allowed: every page is read, also about mail that is not here yet.
    provider.no_sorting = False
    engine.ask("sync/now")
    until(lambda: places() == {"One": 1, "Two": 2, "Three": 0})
    # A round for new mail may ask once more, so the count can be higher.
    until(lambda: len(provider.sorting_asked) >= 3)
    assert "inferenceClassification" in provider.sorting_asked[0]["$select"] and provider.sorting_asked[1:3] == [{"at": "1"}, {"at": "2"}]
    server.add("INBOX", "Later", message_id="<Later@x>")
    until(lambda: places().get("Later") == 2)

    # A change can come without the message id. The question goes on where it stopped.
    provider.sorting += [{"id": "rTwo", "inferenceClassification": "focused"}, {"id": "rOne", "@removed": {"reason": "deleted"}}]
    engine.ask("sync/now")
    until(lambda: places()["Two"] == 1)
    until(lambda: {"at": "4"} in provider.sorting_asked)
    assert all("at" in asked for asked in provider.sorting_asked[1:])
    engine.close()

    # Kept, and asked again from the start when the server forgot.
    provider.sorting = [place("Three", "other")]
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    ready(engine)
    until(lambda: places()["Three"] == 2)
    engine.close()


def test_google(folder):
    sign_in(folder, "google")


def test_change_before_waiting(folder):
    """A change between opening the inbox and waiting for news is not lost."""
    server, engine = setup(folder)
    server.add("INBOX", "Hello")
    uid = next(iter(server.folders["INBOX"].mails))

    def once():
        server.before_idle = None
        server.flag("INBOX", uid, "\\Flagged")
    server.before_idle = once
    engine.ask("account/save", {"config": config(server), "password": server.password})
    until(lambda: engine.inside("INBOX").get("Hello", {}).get("flagged"), 5)
    engine.close()


def test_gmail_archive(folder):
    """All Mail holds everything; the app shows each mail once."""
    server, engine = setup(folder, features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE X-GM-EXT-1")
    server.folders["Archive"].role = "\\All"
    server.add("INBOX", "In both")
    server.add("Archive", "Only archived")
    both = next(iter(server.folders["INBOX"].mails.values()))
    server.add("Archive", "In both")
    twin = list(server.folders["Archive"].mails.values())[-1]
    twin.headers = both.headers
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    assert sorted(m["subject"] for m in engine.mails.values()) == ["In both", "Only archived"]
    engine.close()


def test_gmail_search(folder):
    """Gmail's own search terms, in every folder but spam and trash."""
    server, engine = setup(folder, features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE X-GM-EXT-1 LITERAL-")
    server.folders["Archive"].role = "\\All"
    server.add("INBOX", "Plan", "Zoe <zoe@example.org>")
    server.add("INBOX", "Noise", "Shop <shop@example.org>")
    server.add("Archive", "Old plan", "Zoe <zoe@example.org>")
    server.add("Trash", "Gone plan", "Zoe <zoe@example.org>")
    account = engine.ask("account/save", {"config": config(server), "password": server.password})["id"]
    ready(engine)

    def found(text):
        return sorted(engine.mails[id]["subject"] for id in engine.ask("mails/searchGmail", {"account": account, "text": text}))
    assert found("from:zoe@example.org") == ["Old plan", "Plan"]
    assert found('"quo\\ted"') == [] and found("Zoë") == []
    assert any("CHARSET UTF-8 X-GM-RAW" in line for line in server.log)
    engine.close()


def organized(engine):
    ready(engine)
    return lambda kind, data: engine.ask("organize/save", {"kind": kind, "data": data})["id"]


def test_secure(folder):
    server = Server("ada@example.org", secrets.token_hex(8))
    engine = Engine(str(folder / "mail.db"), MAIL_TEST_CERTIFICATE="ada@example.org")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    status = engine.ask("secure/status", {"from": "ada@example.org", "addresses": ["bob@example.org", "eve@example.org"]})
    assert status == {"sign": True, "missing": ["eve@example.org"]}
    # A draft that will be encrypted stays away from the server.
    one = draft(engine, server, "Sealed", text="The code is 1234", html="<p>The code is 1234</p>", sign=True, encrypt=True)
    engine.ask("outbox/send", {"id": one})
    until(lambda: server.sent)
    data = server.sent[0][2]
    assert b"application/pkcs7-mime" in data and b"1234" not in data and b"multipart/signed" not in data
    until(lambda: server.folders["Sent"].mails)
    server.keep("INBOX", data)
    until(lambda: engine.inside("INBOX").get("Sealed"))
    mail = engine.inside("INBOX")["Sealed"]["id"]
    assert engine.ask("mail/body", {"id": mail})["secure"] == "wrapped"
    inside = engine.ask("mail/secure", {"id": mail})
    assert inside["encrypted"] and "1234" in inside["html"] and inside["signer"]["status"] == "good", inside
    assert engine.ask("secure/check", {"id": mail}) == {"state": "unknown"} # it vouches for itself, so there is nobody to ask
    engine.ask("secure/keep", {"id": mail})
    for changes, code in ({"to": [{"name": "", "address": "eve@example.org"}]}, "noCertificate"), ({"bcc": [{"name": "", "address": "bob@example.org"}]}, "bcc"):
        two = draft(engine, server, "Refused", encrypt=True, **changes)
        assert engine.ask("outbox/send", {"id": two}, ok=False)["code"] == code
    three = draft(engine, server, "Only signed", text="The code is 5678", sign=True)
    engine.ask("outbox/send", {"id": three})
    until(lambda: len(server.sent) == 2)
    server.keep("INBOX", server.sent[1][2])
    until(lambda: engine.inside("INBOX").get("Only signed"))
    mail = engine.inside("INBOX")["Only signed"]["id"]
    body = engine.ask("mail/body", {"id": mail})
    assert body["secure"] == "signed" and "5678" in body["text"] and body["attachments"] == []
    assert engine.ask("mail/secure", {"id": mail})["signer"]["status"] == "good"
    engine.close()


def test_votes(folder):
    server, engine = setup(folder)
    server.add("INBOX", "Labelled", extra="Sensitivity: Company-Confidential\r\n")
    server.add("INBOX", "Far", text="the walrus sings")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    until(lambda: len(engine.inside("INBOX")) == 2)
    assert engine.ask("mail/header", {"id": engine.inside("INBOX")["Labelled"]["id"]})["sensitivity"] == "Company-Confidential"
    account = account_of(engine)
    assert engine.ask("mails/searchServer", {"account": account, "text": "walrus"}) == [engine.inside("INBOX")["Far"]["id"]]
    one = draft(engine, server, "Lunch & more?", votes=["Yes", "No, <never>"])
    engine.ask("outbox/send", {"id": one})
    until(lambda: server.sent)
    data = server.sent[0][2]
    import email, email.policy
    message = email.message_from_bytes(data, policy=email.policy.default)
    html = message.get_body(("html",)).get_content()
    assert "subject=Yes%3A%20Lunch%20%26%20more%3F" in html and "No, &lt;never&gt;" in html and "<never>" not in html
    assert message["Vote-Options"] == "Yes; No%2C%20%3Cnever%3E"
    engine.close()


def test_shared(folder):
    server, engine = setup(folder, features="IDLE MOVE UIDPLUS CONDSTORE SPECIAL-USE NAMESPACE")
    server.shared = "Other Users/"
    server.folders["Other Users/bob/Sent"] = type(server.folders["Sent"])("\\Sent")
    server.add("Other Users/bob/Sent", "From Bob")
    boss = {"name": "The Boss", "address": "boss@example.org"}
    engine.ask("account/save", {"config": config(server, behalf=[boss]), "password": server.password})
    ready(engine)
    until(lambda: engine.inside("Other Users/bob/Sent").get("From Bob"))
    one = draft(engine, server, "For the boss", **{"from": boss})
    engine.ask("outbox/send", {"id": one})
    until(lambda: server.sent)
    sender, _, data = server.sent[0]
    head = data.split(b"\r\n\r\n")[0]
    assert b"boss@example.org" in head and b"Sender: " in head and server.user.encode() in head.split(b"Sender: ")[1].split(b"\r\n")[0]
    assert "boss" not in str(sender) and server.user in str(sender)
    until(lambda: server.folders["Sent"].mails)  # the copy goes to your own folder
    assert len(server.folders["Other Users/bob/Sent"].mails) == 1
    two = draft(engine, server, "Nobody", **{"from": {"name": "", "address": "other@example.org"}})
    assert engine.ask("outbox/send", {"id": two}, ok=False)["code"] == "sender"
    engine.close()


def test_rules(folder):
    server, engine = setup(folder)
    server.add("INBOX", "Old invoice")
    account = engine.ask("account/save", {"config": config(server), "password": server.password})["id"]
    save = organized(engine)
    when = lambda field, op, value="": {"field": field, "op": op, "value": value}
    first = save("rule", {"name": "Bills", "on": True, "all": False, "stop": True,
                  "when": [when("subject", "has", "INVOICE; factuur"), when("text", "has", "pay now")],
                  "do": [{"kind": "move", "value": str(engine.folders["Archive"])}, {"kind": "read"}, {"kind": "label", "value": "Bills"}]})
    second = save("rule", {"name": "Rest", "on": True, "all": True, "when": [when("to", "has", "list@")], "do": [{"kind": "flag"}, {"kind": "pin"}]})
    save("rule", {"name": "Off", "on": False, "all": True, "when": [when("from", "has", "ada")], "do": [{"kind": "delete"}]})
    save("rule", {"name": "Empty", "on": True, "all": True, "when": [when("subject", "has", " ; ")], "do": [{"kind": "delete"}]})
    assert [l["id"] for l in engine.ask("organize/load")["lists"]][:2] == [first, second]
    server.add("INBOX", "Your Factuur")
    server.add("INBOX", "Reminder", text="Please Pay Now")
    server.add("INBOX", "Listed", extra="Cc: Friends <list@example.org>\r\n")
    server.add("INBOX", "Plain")
    until(lambda: {"Your Factuur", "Reminder"} <= set(engine.inside("Archive")) and engine.inside("INBOX").get("Listed", {}).get("flagged"))
    bill = engine.inside("Archive")["Your Factuur"]
    assert not bill["unread"] and "bills" in bill["labels"], bill
    until(lambda: {"Plain", "Listed", "Old invoice"} == set(engine.inside("INBOX")))
    until(lambda: len(server.folders["Archive"].mails) == 2)
    # By hand it only says what it would do.
    rule = {"all": True, "when": [when("subject", "starts", "old")], "do": [{"kind": "delete"}]}
    changes = engine.ask("organize/run", {"rule": rule, "folder": str(engine.folders["INBOX"])})["changes"]
    assert [c["id"] for c in changes] == [engine.inside("INBOX")["Old invoice"]["id"]] and str(changes[0]["folder"]) == str(engine.folders["Trash"])
    assert "Old invoice" in engine.inside("INBOX")
    engine.ask("organize/order", {"ids": [second, first]})
    assert [l["id"] for l in engine.ask("organize/load")["lists"]][:2] == [second, first]
    assert account
    engine.close()


def test_senders(folder):
    server, engine = setup(folder)
    old = server.add("INBOX", "Endless", message_id="<endless@example.org>")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    organized(engine)
    assert old
    engine.ask("sender/verdict", {"address": "@bad.example", "verdict": "blocked"})
    engine.ask("sender/verdict", {"address": "Nice@bad.example", "verdict": "safe"})
    engine.ask("sender/verdict", {"address": "nobody", "verdict": "safe"}, ok=False)
    engine.ask("thread/ignore", {"thread": engine.inside("INBOX")["Endless"]["thread"], "on": True})
    server.add("INBOX", "Buy", "Shop <shop@bad.example>")
    server.add("INBOX", "Hello", "Nice <nice@bad.example>")
    server.add("INBOX", "Re: Endless", extra="In-Reply-To: <endless@example.org>\r\n")
    server.add("Junk", "Lost", "Nice <nice@bad.example>")
    until(lambda: "Buy" in engine.inside("Junk") and "Re: Endless" in engine.inside("Trash") and "Hello" in engine.inside("INBOX"))
    engine.ask("sync/now")
    until(lambda: "Lost" in engine.inside("INBOX"))
    engine.close()


def test_snooze(folder):
    server, engine = setup(folder)
    server.add("INBOX", "Later", flags=["\\Seen"])
    server.add("INBOX", "Ancient", date=time.time() - 40 * 86400)
    engine.ask("account/save", {"config": config(server), "password": server.password})
    organized(engine)
    mail, back = engine.inside("INBOX")["Later"], int(time.time() * 1000) + 1500
    engine.ask("mails/change", {"changes": [{"id": mail["id"], "snoozed": back}]})
    time.sleep(0.5)
    assert engine.mails[mail["id"]]["snoozed"] in (0, back) and not engine.mails[mail["id"]]["unread"]
    until(lambda: engine.mails[mail["id"]]["snoozed"] == -back)
    assert engine.mails[mail["id"]]["unread"] and time.time() * 1000 >= back
    engine.close()
    # Clean-up happens at the start and then every hour.
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    engine.ask("organize/save", {"kind": "cleanup", "data": {"on": True, "days": 30, "action": "trash",
               "folder": str(next(iter(mail["folder"] for _ in [0])))}})
    engine.close()
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    until(lambda: any(b"Ancient" in m.headers for m in server.folders["Trash"].mails.values()))
    assert any(b"Later" in m.headers for m in server.folders["INBOX"].mails.values())
    engine.close()


def test_absence(folder):
    server, engine = setup(folder)
    account = engine.ask("account/save", {"config": config(server), "password": server.password})["id"]
    save = organized(engine)
    save("vacation", {"on": True, "account": account, "from": int(time.time() * 1000) - 5000, "to": 0, "subject": "Away", "text": "Back Monday"})
    server.add("INBOX", "Question", "Zoe <zoe@example.org>", to="Ada <ada@localhost>")
    server.add("INBOX", "Again", "Zoe <zoe@example.org>", to="Ada <ada@localhost>")
    server.add("INBOX", "News", "Shop <shop@example.org>", to="Ada <ada@localhost>", extra="List-Unsubscribe: <mailto:x@example.org>\r\n")
    server.add("INBOX", "Robot", "Robot <no-reply@example.org>", to="Ada <ada@localhost>")
    until(lambda: server.sent)
    time.sleep(1)
    assert len(server.sent) == 1, server.sent
    _, to, data = server.sent[0]
    assert "zoe@example.org" in to[0] and b"Auto-Submitted: auto-replied" in data and b"Back Monday" in data
    engine.close()


def test_pop(folder):
    server, engine = setup(folder)
    raw = (b"From: Zoe <zoe@example.org>\r\nTo: ada@localhost\r\nSubject: %s\r\nMessage-ID: <%s@example.org>\r\n"
           b"Date: Tue, 14 Jul 2026 10:00 +0200\r\nMIME-Version: 1.0\r\nContent-Type: multipart/mixed; boundary=\"a;b\"\r\n\r\nintro\r\n"
           b"--a;b\r\nContent-Type: multipart/alternative; boundary=a\r\n\r\n--a\r\nContent-Type: text/plain\r\n\r\n.dot first\r\n"
           b"--a\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<p>caf\xc3\xa9</p>\r\n--a--\r\n"
           b"--a;b\r\nContent-Type: application/pdf; name=\"x.pdf\"\r\nContent-Transfer-Encoding: base64\r\n"
           b"Content-Disposition: attachment; filename*=utf-8''caf%%C3%%A9.pdf\r\n\r\nJVBERi0xLjQK\r\n--a;b--\r\n")
    server.post = {"u1": raw % (b"One", b"1"), "u2": raw % (b"Two", b"2")}
    box = config(server)
    box["imap"].update(port=server.pop_port, protocol="pop3", leaveDays=0)
    assert engine.ask("account/test", {"config": box, "password": server.password})["imap"]["ok"]
    assert engine.ask("account/test", {"config": box, "password": "no"})["imap"]["code"] == "login"
    account = engine.ask("account/save", {"config": box, "password": server.password})["id"]
    ready(engine)
    one = engine.inside("INBOX")["One"]
    assert one["date"] == 1784016000000 and one["attachments"] and one["unread"], one
    body = engine.ask("mail/body", {"id": one["id"]})
    assert "café" in body["html"] and ".dot" in body["text"] and body["attachments"][0]["name"] == "café.pdf", body
    assert base64.b64decode(engine.ask("file", body["attachments"][0]["id"])["data"]) == b"%PDF-1.4\n"
    engine.ask("mails/change", {"changes": [{"id": one["id"], "folder": engine.folders["Archive"], "unread": False, "flagged": True}]})
    server.post["u3"] = raw % (b"Three", b"3")
    engine.ask("sync/now")
    until(lambda: set(engine.inside("INBOX")) >= {"Two", "Three"})
    assert len(server.post) == 3 and sum(l.startswith("RETR") for l in server.log) == 3
    engine.close()
    # No longer leaving mail there takes away what was collected.
    engine = Engine(str(folder / "mail.db"))
    engine.ask("app/load")
    box["imap"]["leaveDays"] = -1
    engine.ask("account/save", {"id": account, "config": box})
    until(lambda: not server.post)
    until(lambda: engine.status.get("state") == "ready")
    assert {m["subject"]: (m["unread"], m["flagged"]) for m in engine.mails.values()}["One"] == (False, True)
    assert set(engine.inside("Archive")) == {"One"}
    engine.close()


def test_server_filters(folder):
    server, engine = setup(folder)
    box = config(server)
    box["imap"]["sievePort"] = server.sieve_port
    account = engine.ask("account/save", {"config": box, "password": server.password})["id"]
    save = organized(engine)
    save("rule", {"name": "A", "on": True, "all": True, "stop": True, "when": [{"field": "subject", "op": "has", "value": 'say "hi"; bye'}],
                  "do": [{"kind": "move", "value": str(engine.folders["Archive"])}, {"kind": "read"}]})
    save("vacation", {"on": True, "server": True, "account": account, "from": 0, "to": 0, "subject": "Away", "text": "Until\n.Monday"})
    assert engine.ask("organize/server", {"account": account})["skipped"] == 0
    text = server.scripts[server.active]
    assert 'fileinto "Archive"' in text and 'say \\"hi\\"' in text and "vacation" in text, text
    server.scripts["mine"], server.active = "keep;", "mine"
    assert engine.ask("organize/server", {"account": account}, ok=False)["code"] == "occupied"
    assert server.active == "mine"
    engine.close()


def test_receipts(folder):
    """Invoices and tickets are found, corrected by hand and stay that way."""
    server, engine = setup(folder)
    server.add("INBOX", "Invoice 2026-14", text="Dear customer,\nTotal: EUR 1.234,50\nThank you.")
    server.add("INBOX", "Lunch", text="Shall we have lunch?")
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    mails = engine.inside("INBOX")
    until(lambda: not engine.ask("receipts/scan", None)["more"])
    load = lambda: {one["mail"]: one for one in engine.ask("receipts/load", None)["receipts"]}
    invoice, lunch = mails["Invoice 2026-14"]["id"], mails["Lunch"]["id"]
    assert load() == {invoice: {"mail": invoice, "kind": "invoice", "cents": 123450, "currency": "EUR"}}, load()
    engine.ask("receipts/change", {"mail": invoice, "kind": "", "cents": -1, "currency": ""})
    engine.ask("receipts/change", {"mail": lunch, "kind": "receipt", "cents": 1250, "currency": "EUR"})
    engine.ask("receipts/scan", None)
    assert load() == {lunch: {"mail": lunch, "kind": "receipt", "cents": 1250, "currency": "EUR"}}, load()


def test_transfer(folder):
    server, engine = setup(folder)
    other = Server("bob@localhost", secrets.token_hex(8))
    when = time.time() - 9 * 86400
    asked = []
    port = serve(lambda method, path, headers, body: asked.append((method, path, body)) or (200, {}, ""))
    server.add("INBOX", "Wander", flags=["\\Seen", "\\Flagged"], date=when,
               extra="List-Unsubscribe: <mailto:x@y>, <%sstop?id=1>\r\nList-Unsubscribe-Post: List-Unsubscribe=One-Click\r\n" % port)
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    mail = engine.inside("INBOX")["Wander"]["id"]
    before = dict(engine.folders)
    second = engine.ask("account/save", {"config": config(other), "password": other.password})["id"]
    until(lambda: engine.status.get("state") == "ready" and engine.status["id"] == second)
    until(lambda: engine.folders["Archive"] != before["Archive"])
    engine.ask("mails/transfer", {"ids": [mail], "folder": engine.folders["Archive"]})
    copy = next(iter(other.folders["Archive"].mails.values()))
    assert {"\\Seen", "\\Flagged"} <= copy.flags and other.stamps[-1] == time.strftime("%d-%b-%Y %H:%M:%S +0000", time.gmtime(int(when)))
    assert base64.b64decode(engine.ask("raw", mail)["data"]).endswith(b"Hello")
    engine.ask("mail/header", {"id": mail})
    engine.ask("mail/unsubscribe", {"id": mail})
    assert asked == [("POST", "/stop?id=1", "List-Unsubscribe=One-Click")], asked
    found = engine.ask("account/server", {"account": 1})
    assert found["used"] == 10240 and found["limit"] == 512 * 1024 and before["Sent"] in found["subscribed"], found
    engine.ask("folder/subscribe", {"account": 1, "id": before["Archive"], "on": True})
    assert "Archive" in server.subscribed
    engine.close()


def test_import(folder):
    server, engine = setup(folder)
    engine.ask("account/save", {"config": config(server), "password": server.password})
    ready(engine)
    big = secrets.token_bytes(300_000)
    when = 1_600_000_000

    def bring(**options):
        old = PstFile(**options)
        top = old.folder("Old mail")
        work = old.folder("Work/2020", top)
        old.folder("Nothing here", top)
        old.message(top, "RE: Lunch", prefix="RE: ", text="At noon?", sender=("Grace", "grace@localhost"), date=when, read=True, flagged=True,
                    to=[("Ada", "ada@localhost", 1), ("Bob", "/O=OFFICE/CN=BOB", 2), ("Eve", "eve@localhost", 3)], identifier="<lunch@localhost>")
        old.message(top, "Dentist", kind="IPM.Appointment", text="x", sender=("Ada", "ada@localhost"), date=when)
        inner = old.item("Inside", text="Deep down", sender=("Eve", "eve@localhost"), date=when)
        old.message(work, "Caf\u00e9 plans", html="<p>Gr\u00fc\u00dfe <img src='cid:pic1'></p>", sender=("Zo\u00eb", "zoe@localhost"), date=when + 60,
                    files=[("report.bin", big, None), ("dot.png", PIXEL_DATA, "pic1")], inner=inner)
        old.message(work, "Rich", rtf=b"{\\rtf1\\ansi\\ansicpg1252 Caf\\'e9\\par two}", sender=("Eve", "eve@localhost"), date=when)
        path = folder / f"old {len(options)}{options.get('coding')}.pst"
        path.write_bytes(old.build())
        engine.news.clear()
        engine.ask("import/file", {"account": 1, "path": str(path)})
        return path, until(lambda: engine.news)[0]

    for options in ({"coding": 1}, {"coding": 2, "wide": False}, {"coding": 0}):
        for name in [name for name in server.folders if name.startswith("Import")]:
            del server.folders[name]
        path, result = bring(**options)
        assert (result["added"], result["skipped"], result["failed"], result["problem"]) == (3, 1, 0, ""), result
        mails = {}
        for name, box in server.folders.items():
            if name.startswith("Import"):
                for mail in box.mails.values():
                    mails[name.split("/", 1)[-1]] = mails.get(name.split("/", 1)[-1], []) + [(mail, email.message_from_bytes(mail.raw, policy=email.policy.default))]
        assert set(mails) == {"Old mail", "Old mail/Work-2020"}, mails.keys()
        stored, lunch = mails["Old mail"][0]
        assert {"\\Seen", "\\Flagged"} <= stored.flags and lunch["Subject"] == "RE: Lunch" and lunch["Message-ID"] == "<lunch@localhost>"
        assert lunch["From"] == "Grace <grace@localhost>" and lunch["To"] == "Ada <ada@localhost>" and "eve@localhost" in lunch["Bcc"], lunch.items()
        assert lunch["Cc"].startswith("Bob <") and lunch["Date"].datetime.timestamp() == when and "At noon?" in lunch.get_content()
        cafe = next(mail for _, mail in mails["Old mail/Work-2020"] if mail["Subject"].startswith("Caf"))
        assert cafe["Subject"] == "Caf\u00e9 plans" and "Gr\u00fc\u00dfe" in cafe.get_body(("html",)).get_content()
        parts = {part.get_filename(): part for part in cafe.walk() if part.get_filename()}
        assert parts["report.bin"].get_content() == big and parts["dot.png"]["Content-ID"] == "<pic1>"
        assert "Inside.eml" in parts, parts.keys()
        rich = next(mail for _, mail in mails["Old mail/Work-2020"] if mail["Subject"] == "Rich")
        assert rich.get_content().split() == ["Caf\u00e9", "two"], rich.get_content()
    # Nothing in a damaged file may bring the program down.
    whole = path.read_bytes()
    for seed in range(60):
        broken = bytearray(whole)
        for spot in secrets.SystemRandom().sample(range(564, len(broken)), 200):
            broken[spot] = secrets.randbelow(256)
        path.write_bytes(broken[:len(broken) // 2] if seed % 10 == 0 else broken)
        engine.news.clear()
        kind = "import/file"
        engine.process.stdin.write(kind + " " + json.dumps({"account": 1, "path": str(path)}) + "\n")
        engine.process.stdin.flush()
        if engine.answers.get(timeout=20)[0] == "ok":
            until(lambda: engine.news)
    path.write_bytes(b"x" * 1000)
    assert engine.ask("import/file", {"account": 1, "path": str(path)}, ok=False)["code"] == "pst.format"
    engine.close()


def run(test):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        try:
            test(pathlib.Path(folder))
            return f"ok     {test.__name__}"
        except Exception:
            import traceback
            return f"FAILED {test.__name__}\n{traceback.format_exc(limit=3)}"


if __name__ == "__main__":
    tests = [value for name, value in list(globals().items()) if name.startswith("test_") and (len(sys.argv) < 2 or sys.argv[1] in name)]
    unit = subprocess.run([EXE]).returncode if len(sys.argv) < 2 else 0
    with concurrent.futures.ThreadPoolExecutor() as pool:
        results = list(pool.map(run, tests))
    print("\n".join(results))
    sys.exit(unit or any(line.startswith("FAILED") for line in results))
