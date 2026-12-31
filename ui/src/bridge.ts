import {useBridge, type CrBridge} from "@getcreact/creact";
import type {GmailFilter, Named, Room, Answer, Busy, ContactFields, DirectoryPerson, EventFields, Invitation, InviteWords, Part, PlannerItem, Reminder, TaskFields, Address, ListItem, ListKind, Verdict, Verdicts, DraftContent, DraftFile, MailHeader, OpenDraft, OutboxItem, Snippet, Account, AccountConfig, AccountStatus, Category, Color, Failure, FocusSender, Folder, Mail, MailBody, SecureBody, MailChange, Planner, PlannerStatus, Server, Receipt, ReceiptKind} from "./types";

// Messages between React and the C++ host. Keep in sync with AppRouter in host/main.cpp
// and with host/mail/engine.cpp. Sizes are in UI pixels.
export type Rect = {x: number; y: number; width: number; height: number};

// A right click in the mail or the editor. The answer is the id of one of these items, or -1 for none.
export type WebMenu = {
  type: "mail/menu" | "editor/menu"; token: number; x: number; y: number; editable: boolean; selection: boolean; link: string;
  items: {id: number; name: string; enabled: boolean}[];
  suggestions: string[]; // for the misspelled word that is selected
};

export type AppCommand =
  | {type: "mail/show"; html: string; allowImages: boolean; askLinks: boolean}
  | {type: "mail/print"}
  | {type: "mail/selectAll"}
  | {type: "mail/menu" | "editor/menu"; token: number; item: number}
  | {type: "text/key"; key: "x" | "c" | "v" | "a"} // presses Ctrl with this letter
  | {type: "editor/open"; id: number; message: EditorOpen; allowImages: boolean}
  | {type: "editor/send"; message: EditorCommand}
  | {type: "editor/focus" | "editor/close"}
  | {type: "mail/place" | "editor/place"; area: Rect; holes: Rect[]; visible: boolean}
  | {type: "link/open"; url: string}
  | {type: "mail/window"; title: string; html: string; allowImages: boolean}
  | {type: "shell/tray"; on: boolean; open: string; write: string; quit: string} // while on, closing the window hides it
  | {type: "shell/counter"; count: number}
  | {type: "shell/notify"; id: string; title: string; text: string; detail?: string; actions: {id: string; label: string}[]; silent?: boolean}
  | {type: "window/bar"; bar: Rect; controls: Rect[]; maximize: Rect}
  | {type: "window/minimize" | "window/maximize" | "window/close"};

// To and from the page in host/editor_page.h.
export type EditorOpen = {type: "open"; html: string; text: string; plain: boolean; images: boolean; spelling: boolean; lang: string; focus: boolean};
export type EditorCommand =
  | {type: "run"; name: string; value?: string}
  | {type: "size"; value: number}
  | {type: "html"; html: string; text: string}
  | {type: "text" | "link"; value: string}
  | {type: "table"; rows: number; columns: number}
  | {type: "editTable"; name: "addRow" | "addColumn" | "dropRow" | "dropColumn" | "dropTable"}
  | {type: "signature"; html: string}
  | {type: "plain"; on: boolean}
  | {type: "report"}
  | {type: "people"; text: string; people: Address[]};
export type EditorState = {bold: boolean; italic: boolean; underline: boolean; strike: boolean; bullets: boolean; numbers: boolean; font: string; size: string | number; link: string; table: boolean};
export type EditorEvent =
  | {type: "change"; html: string; text: string; own: string}
  | ({type: "state"} & EditorState)
  | {type: "tooLarge"; name: string}
  | {type: "mention"; text: string}
  | {type: "mentioned"; person: Address}
  | {type: "leave"};

export type MailEvent =
  | {type: "outbox"; items: OutboxItem[]}
  | {type: "outbox/sent"; id: number; subject: string}
  | {type: "outbox/failed"; id: number; subject: string; code: string; detail: string}
  | {type: "outbox/notKept"}
  | {type: "mails/put"; mails: Mail[]}
  | {type: "mails/remove"; ids: number[]}
  | {type: "mails/loaded"}
  | {type: "mails/new"; ids: number[]; snoozed?: boolean}
  | {type: "mails/refused"; count: number}
  | {type: "import/progress"; done: number; total: number}
  | {type: "import/done"; added: number; skipped: number; failed: number; stopped: boolean; problem: string}
  | {type: "folders"; account: number; folders: Folder[]}
  | ({type: "account/status"; id: number} & AccountStatus)
  | ({type: "planner/status"} & PlannerStatus)
  | {type: "planner/changed"; account: number}
  | {type: "planner/reminders"; items: Reminder[]}
  | ({type: "failed"} & Failure);

export type ShellClick = {action: string; id: string};

export type AppEvent =
  | MailEvent
  | ({type: "shell/clicked"} & ShellClick)
  | {type: "shell/write"}
  | {type: "shell/mailto"; url: string}
  | {type: "mail/ready"; ok: boolean}
  | {type: "editor/ready"; ok: boolean}
  | {type: "editor/message"; message: EditorEvent}
  | {type: "editor/files"; id: number; files: DraftFile[]}
  | {type: "files/dropped"}
  | {type: "mail/key"; key: string; ctrl: boolean; shift: boolean}
  | {type: "mail/focus"}
  | WebMenu
  | {type: "mail/blockedImages"; count: number}
  | {type: "mail/link"; url: string}
  | {type: "window/state"; maximized: boolean};

export type TestResult = {ok: true} | ({ok: false} & Failure);
// Empty: keep the stored one. signIn is the handle of a sign-in in the browser.
export type Secrets = {password: string; smtpPassword: string; davPassword: string; signIn: string};
export type SignedIn = {handle: string; address: string; name: string; imap: Server; smtp: Server};

export type AppQueries = {
  "app/info": {req: void; res: {name: string; version: string}};
  "app/load": {
    req: void;
    res: {accounts: Account[]; folders: Folder[]; statuses: ({id: number} & AccountStatus)[]; imageSenders: string[]; categories: Category[]; focusSenders: FocusSender[]};
  };
  "account/discover": {req: {address: string}; res: {found: boolean; provider: string; imap: Server; smtp: Server}};
  "account/test": {req: {id?: number; config: AccountConfig} & Secrets; res: {imap: TestResult; smtp: TestResult; dav: TestResult}};
  "account/dav": {req: {address: string; host: string}; res: {caldav: string; carddav: string}};
  "account/signin": {req: {id?: number; config: AccountConfig; secret: string; address: string}; res: SignedIn}; // answers when the browser is done
  "account/signin/cancel": {req: void; res: object};
  "planner/load": {req: {from: number; to: number}; res: Planner};
  "planner/item": {req: {id: number; at: number}; res: PlannerItem};
  "planner/zones": {req: undefined; res: {zones: string[]; local: string}};
  "planner/save": {
    req: {collection: number; id?: number; at?: number; scope?: "one" | "all"; event?: EventFields; task?: TaskFields; contact?: ContactFields; words?: InviteWords};
    res: {id: number};
  };
  "planner/remove": {req: {id: number; at?: number; scope?: "one" | "all"; words?: InviteWords}; res: unknown};
  "planner/respond": {req: {id: number; at: number; scope: "one" | "all"; status: Answer; comment: string; words?: InviteWords}; res: unknown};
  "planner/invitation": {req: {mail: number}; res: Invitation};
  "planner/accept": {
    req: {mail: number; status: Answer | "counter" | "remove"; collection: number; start?: number; end?: number; comment: string; words?: InviteWords};
    res: unknown;
  };
  "planner/subscribe": {req: {url: string; name: string; color: string}; res: unknown};
  "planner/reminders": {req: undefined; res: {items: Reminder[]}};
  "planner/snooze": {req: {id: number; at: number; until: number}; res: unknown};
  "planner/collection": {req: {id?: number; account: number; kind: Part; name: string; color: string; remove?: boolean}; res: unknown};
  "planner/open": {req: {collection: number}; res: {id: number}};
  "planner/saveFile": {req: {id?: number; collection?: number; csv?: boolean}; res: {name: string}};
  "planner/busy": {req: {account: number; addresses: string[]; from: number; to: number}; res: {items: Busy[]}};
  "planner/search": {req: {account: number; text: string}; res: {items: DirectoryPerson[]}};
  "planner/absence": {req: {account: number; text: string; from: number; until: number}; res: unknown};
  "planner/filters": {req: {account: number}; res: {filters: GmailFilter[]; labels: Named[]}};
  "planner/filterAdd": {req: {account: number} & Partial<GmailFilter>; res: object};
  "planner/filterRemove": {req: {account: number; id: string}; res: object};
  "planner/senders": {req: {account: number}; res: {items: Named[]}}; // the id is the address
  "planner/recall": {req: {mail: number}; res: object};
  "planner/rooms": {req: {account: number}; res: {items: Room[]}};
  "account/save": {req: {id?: number; config: AccountConfig} & Partial<Secrets>; res: {id: number}};
  "account/remove": {req: {id: number}; res: object};
  "sync/now": {req: void; res: object};
  "mails/change": {req: {changes: MailChange[]}; res: object};
  "mails/delete": {req: {ids: number[]}; res: object}; // for good, and only from trash and junk
  "mails/copy": {req: {ids: number[]; account: number; folder: string}; res: object};
  "folder/create": {req: {account: number; parent?: string; name: string}; res: {id: string}};
  "folder/rename": {req: {account: number; id: string; parent?: string; name: string}; res: object}; // no parent: top level
  "folder/delete": {req: {account: number; id: string}; res: object};
  "category/save": {req: {id?: number; name: string; color: Color}; res: Category[]};
  "category/remove": {req: {id: number}; res: Category[]};
  "focus/set": {req: FocusSender; res: object};
  "mails/search": {req: {text: string}; res: number[]};
  "mails/searchGmail": {req: {account: number; text: string; folder?: string}; res: number[]}; // by Google, with its own search terms
  "mails/searchServer": {req: {account: number; text: string}; res: number[]}; // the server also knows mail whose text is not here yet
  "mail/secure": {req: {id: number}; res: SecureBody};
  "secure/status": {req: {from: string; addresses: string[]}; res: {sign: boolean; missing: string[]}};
  "secure/keep": {req: {id: number}; res: object};
  "secure/check": {req: {id: number}; res: {state: "valid" | "revoked" | "unknown"}}; // asks the issuer
  "photo/show": {req: {data: string}; res: {src: string}}; // empty: not a picture
  "speech/start": {req: {text: string; language: string}; res: object}; // answers when the reading is over
  "speech/stop": {req: void; res: object};
  "files/importPst": {req: {account: number}; res: object}; // answers when the file is open; the events tell the rest
  "import/stop": {req: void; res: object};
  "files/text": {req: void; res: {name: string; text: string}}; // no name: cancelled
  "files/saveText": {req: {name: string; text: string}; res: {name: string}};
  "images/allow": {req: {address: string}; res: object};
  "mail/header": {req: {id: number}; res: MailHeader};
  "outbox/list": {req: void; res: OutboxItem[]};
  "outbox/open": {req: {id: number}; res: OpenDraft};
  "outbox/save": {req: {id?: number; content: DraftContent}; res: {id: number}};
  "outbox/send": {req: {id: number; at?: number}; res: object}; // at: not before this time
  "outbox/stop": {req: {id: number}; res: object};
  "outbox/remove": {req: {id: number}; res: object};
  "outbox/close": {req: {id: number}; res: object};
  "outbox/edit": {req: {mail: number}; res: OpenDraft};
  "outbox/removeFile": {req: {id: number; file: number}; res: DraftFile[]};
  "outbox/attachMail": {req: {id: number; mail: number}; res: DraftFile[]};
  "outbox/copyFiles": {req: {id: number; from: number}; res: DraftFile[]};
  "outbox/attachFiles": {req: {id: number; mail: number; opened?: number[]}; res: DraftFile[]};
  "files/choose": {req: {id: number}; res: DraftFile[]};
  "files/dropped": {req: {id: number}; res: DraftFile[]};
  "people/suggest": {req: {text: string}; res: Address[]};
  "snippet/list": {req: void; res: Snippet[]};
  "snippet/save": {req: Omit<Snippet, "id"> & {id?: number}; res: Snippet[]};
  "snippet/remove": {req: {id: number}; res: Snippet[]};
  "mail/body": {req: {id: number}; res: MailBody};
  "receipts/scan": {req: void; res: {more: boolean}};
  "receipts/load": {req: void; res: {receipts: Receipt[]}};
  "receipts/change": {req: Omit<Receipt, "kind"> & {kind: ReceiptKind | ""}; res: object};
  "organize/load": {req: void; res: {lists: ListItem[]; verdicts: Verdicts; ignored: number[]}};
  "organize/save": {req: {kind: ListKind; id?: number; data: ListItem["data"]}; res: {id: number}};
  "organize/remove": {req: {id: number}; res: object};
  "organize/order": {req: {ids: number[]}; res: object};
  "organize/run": {req: {rule: number; folder: string}; res: {changes: MailChange[]}}; // only proposes them
  "organize/server": {req: {account: number}; res: {skipped: number}}; // rules the server cannot do stay here
  "sender/verdict": {req: {address: string; verdict: Verdict | ""}; res: object};
  "thread/ignore": {req: {thread: number; on: boolean}; res: object};
  "mails/transfer": {req: {ids: number[]; folder: string}; res: object}; // copies to another account
  "mail/unsubscribe": {req: {id: number}; res: object};
  "mail/save": {req: {id: number; name: string}; res: {name: string}}; // empty: cancelled
  "account/server": {req: {account: number}; res: {used: number; limit: number; subscribed: string[]}};
  "folder/subscribe": {req: {account: number; id: string; on: boolean}; res: object};
  "app/launch": {req: void; res: {mailto: string}};
  "app/defaultMail": {req: void; res: object};
  "app/registration": {req: {page: "microsoft" | "googleServices" | "googleConsent" | "googleClient"}; res: object}; // opens in the browser
  "attachment/open": {req: {id: number}; res: object};
  "attachment/save": {req: {id: number}; res: {name: string}};
};

export type AppBridge = CrBridge<AppCommand, AppEvent, AppQueries>;

export const useApp = (): AppBridge => useBridge<AppCommand, AppEvent, AppQueries>();
