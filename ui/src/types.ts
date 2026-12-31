export type FolderKind = "inbox" | "sent" | "drafts" | "archive" | "spam" | "trash" | "custom";
export type Security = "tls" | "starttls" | "none";

export type Server = {
  host: string;
  port: number;
  security: Security;
  user: string;
  protocol?: "imap" | "pop3";
  leaveDays?: number; // POP3: 0 leaves mail on the server, -1 takes it off, else after that many days
  sievePort?: number;
  certificate?: string; // fingerprint of the one unknown certificate the user approved
};

export type AccountConfig = {
  address: string;
  name: string;
  imap: Server;
  smtp: Server;
  days: number; // how far back; 0 is everything
  offlineDays: number; // mail this recent is downloaded completely
  pollMinutes: number; // 0 listens for new mail
  paused: boolean;
  replyTo?: string;
  aliases?: Address[]; // other addresses this account may send from
  behalf?: Address[]; // people it may write for; the reader sees who really sent it
  signature?: number; // snippet ids; absent is none
  signatureReply?: number;
  parts?: Part[]; // what comes along besides mail; absent is nothing
  focusedInbox?: boolean; // Microsoft only; absent: as the mailbox itself seems to do
  signIn?: {provider: SignInProvider; client: string}; // instead of a password
  caldav?: string;
  carddav?: string;
  davUser?: string; // empty: the one for incoming mail
  davCertificate?: string;
};

export type Address = {name: string; address: string};

export type DraftContent = {
  account: number;
  from: Address;
  replyTo: string;
  to: Address[];
  cc: Address[];
  bcc: Address[];
  subject: string;
  html: string;
  text: string;
  plain: boolean;
  priority: "high" | "low" | "";
  sensitivity: "" | "Personal" | "Private" | "Company-Confidential";
  receipt: boolean; // asks the reader's program to say it was opened
  delivery: boolean; // asks the servers to say it arrived
  inReplyTo: string;
  references: string;
  answers?: number; // the mail that gets marked as answered or forwarded
  how?: "reply" | "forward";
  votes?: string[];
  sign?: boolean;
  encrypt?: boolean;
};
export type DraftFile = {id: number; name: string; size: number};
export type OpenDraft = {id: number; content: Partial<DraftContent> & {account: number}; files: DraftFile[]};
export type OutboxItem = {
  id: number; account: number; state: "draft" | "waiting" | "sending" | "sent" | "failed"; due: number; updated: number;
  subject: string; to: string; error: string; detail: string; onServer: boolean;
};
export type Snippet = {id: number; kind: "signature" | "template" | "text"; name: string; subject: string; html: string};
export type MailHeader = {
  messageId: string; references: string; from: Address[]; replyTo: Address[]; to: Address[]; cc: Address[]; receiptTo: Address[];
  unsubscribe: string; oneClick: boolean; checks: string; source: string; sensitivity: string;
  votes: string; // the options, each percent-encoded, with ; between them
};

export type Part = "calendar" | "contacts" | "tasks" | "recall" | "rooms"; // the last two: permissions Microsoft gives apart
export type GmailFilter = {
  id: string; from: string; to: string; subject: string; words: string; forward: string; attachment: boolean; add: string[]; remove: string[];
};
export type Named = {id: string; name: string};
export type Room = {name: string; address: string; building: string; seats: number};
export type SignInProvider = "microsoft" | "google";

export type Account = {id: number; config: AccountConfig};
export type Folder = {id: string; account: number; kind: FolderKind; name: string};

export type Failure = {code: string; detail?: string; certificate?: string};

export type AccountStatus =
  | {state: "paused" | "connecting"}
  | {state: "syncing"; folder: number; done: number; total: number}
  | {state: "ready"; at: number}
  | ({state: "offline" | "error"} & Failure);

export type PlannerStatus = {
  account: number;
  state: "none" | "paused" | "syncing" | "ready" | "error";
  problems: ({kind: Part} & Failure)[];
};
export type Collection = {id: number; account: number; kind: Part; name: string; color: string; service: "google" | "microsoft" | "dav" | "local" | "link"; problem: string};
export type Answer = "accepted" | "declined" | "tentative" | "needs-action";
export type Guest = Address & {status?: Answer | ""};
export type PlannerEvent = {
  id: number; collection: number; title: string; place: string; start: number; end: number; allDay: boolean;
  at: number; // which one of a repeating event; 0 when it does not repeat
  repeats: boolean; people: Guest[]; organizer: Guest;
  alarm: number; // minutes before the start, -1: none
  free: boolean; secret: boolean; cancelled: boolean; link: string;
};
export type PlannerItem = PlannerEvent & {mine: boolean; text: string; zone: string; rule: string};
export type EventFields = Pick<PlannerItem, "title" | "place" | "text" | "start" | "end" | "allDay" | "zone" | "rule" | "alarm" | "free" | "secret" | "link" | "people"> & {online: boolean};
export type TaskFields = {title: string; text: string; due: number; done: boolean; starred: boolean; rule: string}; // due 0: no date
export type Task = TaskFields & {id: number; collection: number};
export type ContactFields = {
  name: string; company: string; emails: string[]; phones: string[];
  job: string; address: string; birthday: string; note: string; photo: string; groups: string[];
};
export type Contact = ContactFields & {id: number; collection: number};
export type Busy = {address: string; known: boolean; times: [start: number, end: number][]};
export type DirectoryPerson = {name: string; address: string; job: string; phone: string};
export type Reminder = PlannerEvent;
export type InviteWords = {subject?: string; text?: string; cancelled?: string};
export type Invitation = {method: string; me: string; status: Answer | ""; item: number; newer: boolean; event: PlannerItem};
export type Planner = {
  collections: Collection[];
  events: PlannerEvent[]; // one per occurrence, so a repeating event has the same id more than once
  tasks: Task[];
  contacts: Contact[];
  statuses: PlannerStatus[];
};

export type Mail = {
  id: number;
  account: number;
  folder: string;
  from: string;
  address: string;
  to: string;
  subject: string;
  preview: string;
  signals: string; // why it may be fake: "auth", "name" and "reply", separated by spaces
  date: number;
  unread: boolean;
  flagged: boolean;
  pinned: boolean;
  toMe: boolean;
  mentioned: boolean; // the text calls you by name with an @
  attachments: boolean;
  snoozed: number; // above 0: hidden until then; below 0: came back at that time
  inference: 0 | 1 | 2; // where Microsoft put it: 1 Focused, 2 Other, 0 unknown
  bulk: boolean; // sent to many: newsletters, notifications
  labels: string; // category keywords, separated by spaces; may hold ones we do not know
  thread: number; // the conversation; 0 when not worked out yet
};

export type Color = "red" | "orange" | "green" | "teal" | "blue" | "purple" | "pink" | "gray";
export type Category = {id: number; name: string; color: Color; keyword: string};
export type FocusSender = {address: string; focused: boolean};

export type MailChange = {id: number} & Partial<Pick<Mail, "folder" | "unread" | "flagged" | "pinned" | "labels" | "snoozed">>;

// ---- Order in the mail (host/mail/organizer.h) ----

export type Field = "from" | "to" | "subject" | "text" | "attachment" | "toMe" | "bulk";
export type Op = "has" | "is" | "starts" | "ends" | "not";
export type Test = {field: Field; op: Op; value: string}; // several values with ; between them
export type Act = {kind: "move" | "label" | "read" | "flag" | "pin" | "delete" | "archive" | "junk"; value?: string};
export type Rule = {name: string; on: boolean; account: number; all: boolean; when: Test[]; do: Act[]; stop: boolean};
export type Step = {name: string; do: Act[]};
export type SavedSearch = {name: string; text: string};
export type Cleanup = {on: boolean; account: number; folder: string; days: number; action: "trash" | "archive"};
export type Vacation = {on: boolean; server: boolean; account: number; from: number; to: number; subject: string; text: string};
export type Note = {text: string; color: Color; updated: number};
export type ListData = {rule: Rule; step: Step; search: SavedSearch; cleanup: Cleanup; vacation: Vacation; note: Note; project: Project};
export type ReceiptKind = "invoice" | "receipt" | "ticket" | "parcel";
export type Receipt = {mail: number; kind: ReceiptKind; cents: number; currency: string}; // cents -1: no amount
// What is on a board. The title and the rest are copies, so a card can still be read when its mail is gone.
export type NewCard = {
  type: "mail" | "file" | "event" | "task" | "note"; id: number; title: string; detail: string; date: number;
  address?: string; subject?: string; // of the mail, to find it back after it moved
};
export type Card = NewCard & {key: number; column: number};
export type Project = {name: string; color: Color; updated: number; cards: Card[]};
export type ListKind = keyof ListData;
export type ListItem = {[K in ListKind]: {id: number; kind: K; data: ListData[K]}}[ListKind];
export type Verdict = "blocked" | "safe";
export type Verdicts = {address: string; verdict: Verdict}[];

export type Attachment = {id: number; name: string; size: number};
export type MailBody = {html: string; text: string; misleadingLink: boolean; invitation: boolean; secure: "" | "signed" | "wrapped"; attachments: Attachment[]};
export type Signer = {status: "good" | "other" | "untrusted" | "weak" | "changed"; name: string; address: string; issuer: string; known: boolean};
export type SecureBody = Pick<MailBody, "html" | "text" | "misleadingLink" | "attachments"> & {encrypted: boolean; signer: Signer | null};
