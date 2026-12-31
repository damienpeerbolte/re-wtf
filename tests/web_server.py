"""Calendar servers for the tests: CalDAV/CardDAV, and stand-ins for Microsoft and Google. Only on this computer."""
import base64, datetime, hashlib, http.client, http.server, json, re, secrets, threading, time, urllib.parse
from xml.sax.saxutils import escape


def serve(handle):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def answer(self):
            body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
            status, headers, data = handle(self.command, self.path, self.headers, body)
            data = data.encode()
            self.send_response(status)
            for name, value in {"Content-Length": str(len(data)), **headers}.items():
                self.send_header(name, value)
            self.end_headers()
            self.wfile.write(data)

        do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = do_OPTIONS = do_MKCOL = do_MKCALENDAR = do_PROPFIND = do_REPORT = answer

        def log_message(self, *_): pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_port}/"


class Dav:
    def __init__(self, user, password):
        self.user, self.password = user, password
        self.log, self.fetched, self.refuse, self.move, self.requests = [], [], set(), None, 0
        self.version = 1
        self.schedules = False
        day = datetime.date.today() + datetime.timedelta(days=4)
        self.boxes = {
            "/cal/work/": ("Work & play", "VEVENT", {
                "standup.ics": self.event("Stand-up", 1, "RRULE:FREQ=DAILY;COUNT=5\r\n"),
                "holiday.ics": "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nUID:h\r\nSUMMARY:Holiday\r\n"
                               f"DTSTART;VALUE=DATE:{day:%Y%m%d}\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"}),
            "/cal/chores/": ("Chores", "VTODO", {
                "milk.ics": "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VTODO\r\nUID:m\r\nSUMMARY:Buy milk\r\nEND:VTODO\r\nEND:VCALENDAR\r\n"}),
            "/card/friends/": ("Friends", None, {
                "zoe.vcf": "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Zoë Test\r\nEMAIL;TYPE=home:zoe@example.org\r\nEND:VCARD\r\n"}),
        }
        self.url = serve(self.handle)

    @staticmethod
    def event(title, days, more=""):
        start = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(days=days)
        return (f"BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nUID:{title}\r\nSUMMARY:{title}\r\nDTSTART:{start:%Y%m%dT%H%M%SZ}\r\n"
                f"DURATION:PT15M\r\n{more}END:VEVENT\r\nEND:VCALENDAR\r\n")

    def change(self, box, name, data):
        items = self.boxes[box][2]
        self.version += 1
        if data is None: del items[name]
        else: items[name] = data

    def handle(self, method, path, headers, body):
        self.requests += 1
        self.log.append(f"{method} {headers['Depth']}" if method == "PROPFIND" else method)
        if headers["Authorization"] != "Basic " + base64.b64encode(f"{self.user}:{self.password}".encode()).decode():
            return 401, {}, ""
        if self.move:
            return 301, {"Location": self.move}, ""
        if any(path.startswith(refused) for refused in self.refuse):
            return 403, {}, ""

        def multi(entries):
            return 207, {"Content-Type": "application/xml"}, (
                '<?xml version="1.0" encoding="utf-8"?><D:multistatus xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav" '
                'xmlns:A="urn:ietf:params:xml:ns:carddav" xmlns:S="http://calendarserver.org/ns/">' + "".join(
                    f"<D:response><D:href>{escape(href)}</D:href><D:propstat><D:prop>{props}</D:prop><D:status>HTTP/1.1 200 OK</D:status>"
                    "</D:propstat></D:response>" for href, props in entries) + "</D:multistatus>")

        if method == "OPTIONS":
            return 200, {"DAV": "1, 3, calendar-access" + (", calendar-auto-schedule" if self.schedules else "")}, ""
        if method in ("MKCOL", "MKCALENDAR"):
            name = re.search(r"displayname[^>]*>([^<]*)<", body)
            self.version += 1
            self.boxes[path.rstrip("/") + "/"] = (name[1] if name else "?", None if "addressbook" in body else "VTODO" if "VTODO" in body else "VEVENT", {})
            return 201, {}, ""
        if method in ("PUT", "DELETE"):
            box, _, name = path.rpartition("/")
            items = self.boxes[box + "/"][2]
            has = '"' + hashlib.md5(items[name].encode()).hexdigest() + '"' if name in items else None
            if (headers["If-Match"] and headers["If-Match"] != has) or (headers["If-None-Match"] == "*" and has):
                return 412, {}, ""
            if method == "DELETE" and not has: return 404, {}, ""
            self.change(box + "/", name, None if method == "DELETE" else body)
            return 204 if has else 201, {} if method == "DELETE" else {"ETag": '"' + hashlib.md5(body.encode()).hexdigest() + '"'}, ""

        etag = lambda data: "<D:getetag>&quot;" + hashlib.md5(data.encode()).hexdigest() + "&quot;</D:getetag>"
        if path == "/":
            return 301, {"Location": "/start"}, ""
        if path == "/start":
            return multi([("/start", "<D:current-user-principal><D:href>/me/</D:href></D:current-user-principal>")])
        if path == "/me/":
            return multi([("/me/", "<C:calendar-home-set><D:href>/cal/</D:href></C:calendar-home-set>"
                                   "<A:addressbook-home-set><D:href>/card/</D:href></A:addressbook-home-set>")])
        if path in ("/cal/", "/card/"):
            entries = [(path, "<D:resourcetype><D:collection/></D:resourcetype>")]
            for href, (name, holds, items) in self.boxes.items():
                if not href.startswith(path): continue
                kind = f'<C:supported-calendar-component-set><C:comp name="{holds}"/></C:supported-calendar-component-set>' if holds else ""
                entries.append((href, f"<D:resourcetype><D:collection/>{'<C:calendar/>' if holds else '<A:addressbook/>'}</D:resourcetype>"
                                      f"<D:displayname>{escape(name)}</D:displayname><S:getctag>v{self.version}</S:getctag>{kind}"))
            return multi(entries)
        if path in self.boxes:
            holds, items = self.boxes[path][1:]
            if method == "PROPFIND":
                return multi([(path, "<D:resourcetype><D:collection/></D:resourcetype>")] +
                             [(path + name, etag(data) + "<D:resourcetype/>") for name, data in items.items()])
            wanted = re.findall(r"<d:href>([^<]*)</d:href>", body)
            self.fetched.append(wanted)
            tag = "C:calendar-data" if holds else "A:address-data"
            return multi([(href, etag(data) + f"<{tag}>{escape(data)}</{tag}>") for href in wanted
                          if (data := items.get(href.removeprefix(path)))])
        return 404, {}, ""


def browser(url, allow=True):
    """What the user and the provider do in the browser. Returns what the app asked for."""
    asked = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(url).query))
    back = urllib.parse.urlsplit(asked["redirect_uri"])

    def visit(query):
        connection = http.client.HTTPConnection("127.0.0.1", back.port, timeout=5)
        connection.request("GET", "/?" + urllib.parse.urlencode(query))
        return connection.getresponse().status

    # Someone else on this computer guesses; the app keeps waiting.
    assert visit({"code": "evil", "state": "guess"}) == 404
    Provider.asked = asked
    code = secrets.token_hex(8)
    Provider.codes[code] = asked
    assert visit({"code": code, "state": asked["state"]} if allow else {"error": "access_denied", "state": asked["state"]}) == 200
    return asked


class Provider:
    codes = {}

    def __init__(self, name):
        self.microsoft = name == "microsoft"
        self.sorting, self.no_sorting, self.sorting_asked = [], True, []  # what the inbox delta tells, in order; no_sorting: not allowed
        self.good, self.refresh, self.pages, self.revoked = {}, None, 0, False
        self.writes = []
        self.sent, self.recalled = {}, []  # message id and number of what can be recalled
        self.filters = [{"id": "f/1", "criteria": {"from": "news@example.org"}, "action": {"addLabelIds": ["L1"], "removeLabelIds": ["INBOX"]}}]
        self.contacts = [{"id": "b", "changeKey": "1", "displayName": "Bob", "companyName": "Bob Inc", "emailAddresses": [{"address": "bob@example.org"}],
                          "mobilePhone": "+31 6", "businessPhones": [], "homePhones": []}] if self.microsoft else [
                         {"resourceName": "people/b", "etag": "1", "names": [{"displayName": "Bob"}], "organizations": [{"name": "Bob Inc"}],
                          "emailAddresses": [{"value": "bob@example.org"}], "phoneNumbers": [{"value": "+31 6"}]}]
        soon = datetime.datetime.now(datetime.timezone.utc).replace(second=0, microsecond=0) + datetime.timedelta(days=1)
        self.meeting = int(soon.timestamp() * 1000)
        self.day_off = (datetime.date.today() + datetime.timedelta(days=5)).isoformat()
        after = (datetime.date.today() + datetime.timedelta(days=6)).isoformat()
        if self.microsoft:
            self.events = [
                {"id": "1/=", "changeKey": "a", "subject": "Meeting", "isAllDay": False, "location": {"displayName": "Room"},
                 "start": {"dateTime": f"{soon:%Y-%m-%dT%H:%M:%S}.0000000"}, "end": {"dateTime": f"{soon:%Y-%m-%dT%H:%M:%S}.0000000"}},
                {"id": "x", "changeKey": "a", "subject": "Cancelled", "isCancelled": True},
                {"id": "2", "changeKey": "a", "subject": "Day off", "isAllDay": True, "bodyPreview": None,
                 "start": {"dateTime": self.day_off + "T00:00:00.0000000"}, "end": {"dateTime": after + "T00:00:00.0000000"}}]
        else:
            self.events = [
                {"id": "1", "etag": '"a"', "summary": "Meeting", "start": {"dateTime": f"{soon:%Y-%m-%dT%H:%M:%SZ}"},
                 "end": {"dateTime": f"{soon:%Y-%m-%dT%H:%M:%SZ}"}},
                {"id": "x", "etag": '"a"', "status": "cancelled"},
                {"id": "2", "etag": '"a"', "summary": "Day off", "start": {"date": self.day_off}, "end": {"date": after}}]
        self.tasks = [{"id": "k", "@odata.etag": "1", "title": "Call Bob", "status": "notStarted",
                       "dueDateTime": {"dateTime": self.day_off + "T00:00:00.0000000"}}] if self.microsoft else [
                      {"id": "k", "etag": "1", "title": "Call Bob", "status": "needsAction", "due": self.day_off + "T00:00:00.000Z"}]
        self.url = serve(self.handle)

    def write(self, method, path, query, body):
        """Create, change and remove, the way both services do it: a change gives back the whole item with a new mark."""
        self.writes.append((method, path, query, body))
        mark = {"changeKey" if self.microsoft else "etag": secrets.token_hex(4)}
        if path.endswith(("/accept", "/decline", "/tentativelyAccept")): return {}
        if path.endswith("/getSchedule"):
            return {"value": [{"scheduleId": one, "scheduleItems": [{"status": "busy", "start": {"dateTime": self.day_off + "T09:00:00.0000000", "timeZone": "UTC"},
                                                                    "end": {"dateTime": self.day_off + "T10:00:00.0000000", "timeZone": "UTC"}}]} for one in body["schedules"]]}
        if path.endswith("/freeBusy"):
            return {"calendars": {one["id"]: {"busy": [{"start": self.day_off + "T09:00:00Z", "end": self.day_off + "T10:00:00Z"}]} for one in body["items"]}}
        if path.endswith(("/mailboxSettings", "/settings/vacation")): return {}
        for side in ("start", "end"): # given back in universal time
            if body.get(side, {}).get("dateTime") and not body.get("isAllDay"):
                moment = datetime.datetime.fromisoformat(body[side]["dateTime"][:19]).astimezone(datetime.timezone.utc)
                body[side] = {"dateTime": f"{moment:%Y-%m-%dT%H:%M:%S}" + (".0000000" if self.microsoft else "Z")}
        bag, key = (self.contacts, "id" if self.microsoft else "resourceName") if "ontact" in path else (self.tasks, "id") if "/tasks" in path else (self.events, "id")
        if method == "POST":
            made = {**body, key: ("people/" if key != "id" else "") + secrets.token_hex(4), **mark}
            bag.append(made)
            return made
        name = path.removeprefix("/people/").split(":")[0] if key != "id" else path.split("/events/")[-1] if "/events/" in path else path.rpartition("/")[2]
        one = next((one for one in bag if one.get(key) == name), None)
        if not one: return None
        if method == "DELETE": bag.remove(one)
        else: one.update({**body, key: name, **mark})
        return one

    def withdraw(self, for_good=False):
        self.good.clear()
        self.revoked = for_good

    def token(self, form):
        fail = lambda error: (400, {}, json.dumps({"error": error, "error_description": "The test says no"}))
        # Microsoft refuses a desktop app that sends a secret, Google one that does not.
        if form["client_id"] != "the-client" or form.get("client_secret") != (None if self.microsoft else "client-secret"):
            return fail("invalid_client")
        if form["grant_type"] == "authorization_code":
            asked = self.codes.pop(form["code"], None)
            proof = base64.urlsafe_b64encode(hashlib.sha256(form["code_verifier"].encode()).digest()).decode().rstrip("=")
            if not asked or proof != asked["code_challenge"] or form["redirect_uri"] != asked["redirect_uri"]:
                return fail("invalid_grant")
        elif self.revoked or form["refresh_token"] != self.refresh:
            return fail("invalid_grant")
        scope = form.get("scope", "")
        both = "graph.microsoft.com" in scope and "outlook.office.com" in scope
        if both:
            return fail("invalid_scope")
        if self.microsoft and "Mail.ReadBasic" in scope and self.no_sorting:
            return fail("invalid_grant")
        token = secrets.token_hex(16)
        for resource in (["sorting" if "Mail.ReadBasic" in scope else "recall" if "Mail.ReadWrite" in scope else "rooms" if "Place." in scope else "data" if "graph" in scope else "mail"] if self.microsoft else ["mail", "data"]):
            self.good[resource] = token
        self.refresh = secrets.token_hex(16) if self.microsoft or not self.refresh else self.refresh
        claims = base64.urlsafe_b64encode(json.dumps({"email": "ada@localhost", "name": "Ada"}).encode()).decode().rstrip("=")
        return 200, {}, json.dumps({"access_token": token, "refresh_token": self.refresh, "expires_in": 3600, "id_token": f"x.{claims}.x",
                                    "scope": "https://mail.google.com/" if not self.microsoft else scope})

    def handle(self, method, path, headers, body):
        path, _, query = path.partition("?")
        if path == "/token":
            return self.token(dict(urllib.parse.parse_qsl(body, keep_blank_values=True)))
        if self.microsoft and path == "/graph/me/mailFolders/inbox/messages/delta":
            if "sorting" not in self.good or headers["Authorization"] != "Bearer " + self.good["sorting"]:
                return 401, {}, "{}"
            query = dict(urllib.parse.parse_qsl(query))
            self.sorting_asked.append(query)
            at = int(query.get("at", 0))
            if at > len(self.sorting): return 410, {}, "{}"
            on = min(at + 1, len(self.sorting))
            link = "@odata.nextLink" if on < len(self.sorting) else "@odata.deltaLink"
            return 200, {"Content-Type": "application/json"}, json.dumps({"value": self.sorting[at:on], link: f"{self.url.rstrip('/')}{path}?at={on}"})
        reply = lambda value: (200, {"Content-Type": "application/json"}, json.dumps(value))
        apart = {"/graph/places/microsoft.graph.room": "rooms", "/graph/me/mailFolders/sentitems/messages": "recall"}.get(path)
        if self.microsoft and (apart or path.startswith("/beta/")):
            if headers["Authorization"] != "Bearer " + self.good.get(apart or "recall", "?"): return 401, {}, "{}"
            query = dict(urllib.parse.parse_qsl(query))
            if apart == "rooms":
                if "$skip" in query: return reply({"value": [{"displayName": "Attic", "emailAddress": "attic@example.org", "building": None, "capacity": None}]})
                return reply({"value": [{"displayName": "Cellar", "emailAddress": "cellar@example.org", "building": "Main", "capacity": 8}],
                              "@odata.nextLink": self.url.rstrip("/") + path + "?$skip=1"})
            if apart == "recall":
                return reply({"value": [{"id": number} for name, number in self.sent.items() if query["$filter"] == f"internetMessageId eq '{name}'"]})
            assert method == "POST" and path.endswith("/recall")
            self.recalled.append(urllib.parse.unquote(path.split("/")[-2]))
            return 202, {}, ""
        if "data" not in self.good or headers["Authorization"] != "Bearer " + self.good["data"]:
            return 401, {}, "{}"
        query = dict(urllib.parse.parse_qsl(query))
        path = urllib.parse.unquote(path)
        if path.startswith("/gmail/users/me/settings/filters"):
            if method == "GET": return reply({"filter": self.filters})
            if method == "POST":
                self.filters.append({"id": f"f/{len(self.filters) + 1}", **json.loads(body)})
                return reply(self.filters[-1])
            self.filters = [one for one in self.filters if one["id"] != path.split("/filters/")[1]]
            return 204, {}, ""
        if method != "GET":
            done = self.write(method, path, query, json.loads(body) if body else {})
            return (404, {}, "{}") if done is None else (204, {}, "") if method == "DELETE" else reply(done)

        def paged(name, entries):  # one entry a page
            self.pages += "page" in query or "pageToken" in query
            at = int(query.get("page", query.get("pageToken", 0)))
            more = at + 1 < len(entries)
            result = {name: entries[at:at + 1]}
            if more and self.microsoft: result["@odata.nextLink"] = self.url.rstrip("/") + urllib.parse.quote(path) + f"?page={at + 1}"
            if more and not self.microsoft: result["nextPageToken"] = str(at + 1)
            return reply(result)

        if self.microsoft:
            match path.removeprefix("/graph/me"):
                case "/calendars": return paged("value", [{"id": "c/1", "name": "Calendar", "hexColor": ""}])
                case "/calendars/c/1/calendarView": return paged("value", self.events)
                case "/contactFolders": return paged("value", [{"id": "f", "displayName": "More"}])
                case "/contactFolders/f/contacts": return paged("value", [])
                case "/contacts": return paged("value", self.contacts)
                case "/todo/lists": return paged("value", [{"id": "t", "displayName": "Tasks"}])
                case "/todo/lists/t/tasks": return paged("value", self.tasks)
        else:
            match path:
                case "/calendar/users/me/calendarList": return paged("items", [{"id": "ada@localhost", "summary": "Ada", "backgroundColor": "#ff0000"}])
                case "/calendar/calendars/ada@localhost/events": return paged("items", self.events)
                case "/people/people/me/connections": return paged("connections", self.contacts)
                case "/gmail/users/me/labels": return reply({"labels": [{"id": "INBOX", "name": "INBOX", "type": "system"}, {"id": "L1", "name": "News", "type": "user"}]})
                case "/gmail/users/me/settings/sendAs": return reply({"sendAs": [
                    {"sendAsEmail": "ada@localhost", "isPrimary": True}, {"sendAsEmail": "info@example.org", "displayName": "Info", "verificationStatus": "accepted"},
                    {"sendAsEmail": "other@example.org", "verificationStatus": "pending"}]})
                case "/tasks/users/@me/lists": return paged("items", [{"id": "t", "title": "Tasks"}])
                case "/tasks/lists/t/tasks": return paged("items", self.tasks)
            if path == "/people/people:searchDirectoryPeople":
                return reply({"people": [{"names": [{"displayName": "Cas"}], "emailAddresses": [{"value": "cas@example.org"}]}]})
        if path == "/graph/me/people":
            return reply({"value": [{"displayName": "Cas", "scoredEmailAddresses": [{"address": "cas@example.org"}]}]})
        return 404, {}, "{}"
