import * as compose from "./compose";
import {closeInner} from "./escape";
import type {TextKey} from "./i18n";
import {dispatch} from "./mailWindow";
import {ask} from "./host";
import {getMail, SNOOZED, UNIFIED} from "./mailbox";
import * as organizer from "./organizer";
import {eventFromMail, taskFromMail} from "./planner";
import {closeMenu, menuKey} from "./menu";
import {mailCard} from "./projects";
import * as store from "./store";

export type Command = {
  text: TextKey;
  detail?: TextKey; // for example the theme name
  keys?: string; // "Ctrl+Shift+I"; more than one separated by spaces, the first is shown
  needsMail?: boolean;
  run: () => void;
};

const {changeSettings} = store;

const themes = (["acid", "blackout", "pink", "light"] as const).map(
  (theme): Command => ({text: "theme", detail: theme, run: () => changeSettings({theme})}),
);
const panes = (["right", "bottom", "off"] as const).map(
  (pane): Command => ({text: "pane", detail: pane, run: () => changeSettings({pane})}),
);
const densities = (["compact", "roomy"] as const).map(
  (density): Command => ({text: "density", detail: density, run: () => changeSettings({density})}),
);
const filters = (["all", "unread", "flagged", "attachment", "toMe", "mentioned", "focused", "other"] as const).map(
  (filter): Command => ({text: "goTo", detail: filter, run: () => store.setFilter(filter)}),
);

// In the account of the open folder, or the first one.
function newFolder(): void {
  const {folders, folder, accounts} = store.getState();
  const account = folders.find((entry) => entry.id === folder)?.account ?? accounts[0]?.id;
  if (account !== undefined) store.setDialog({kind: "create", account});
}

// Same keys as Outlook where Outlook has one.
export const commands: Command[] = [
  {text: "writeMail", keys: "Ctrl+N", run: () => compose.writeMail()},
  {text: "reply", keys: "Ctrl+R", needsMail: true, run: () => void compose.answer("reply")},
  {text: "replyAll", keys: "Ctrl+Shift+R", needsMail: true, run: () => void compose.answer("all")},
  {text: "forward", keys: "Ctrl+F", needsMail: true, run: () => void compose.answer("forward")},
  {text: "forwardFile", needsMail: true, run: () => compose.forwardAsFile()},
  {text: "print", keys: "Ctrl+P", needsMail: true, run: () => dispatch({type: "mail/print"})},
  {text: "outbox", run: () => store.setView("outbox")},
  {text: "doArchive", keys: "Backspace", needsMail: true, run: () => store.moveSelected("archive")},
  {text: "doDelete", keys: "Delete Ctrl+D", needsMail: true, run: () => store.moveSelected("trash")},
  {text: "doJunk", needsMail: true, run: () => store.moveSelected("spam")},
  {text: "doRead", keys: "Ctrl+Q", needsMail: true, run: () => store.setUnread(false)},
  {text: "doUnread", keys: "Ctrl+U", needsMail: true, run: () => store.setUnread(true)},
  {text: "doFlag", keys: "Insert", needsMail: true, run: store.toggleFlag},
  {text: "doPin", needsMail: true, run: store.togglePin},
  {text: "doMove", keys: "Ctrl+Shift+V", needsMail: true, run: () => store.setDialog({kind: "move"})},
  {text: "doCopy", keys: "Ctrl+Shift+Y", needsMail: true, run: () => store.setDialog({kind: "copy"})},
  {text: "doLabel", needsMail: true, run: () => store.setDialog({kind: "labels"})},
  {text: "toFocused", needsMail: true, run: () => store.setFocused(true)},
  {text: "toOther", needsMail: true, run: () => store.setFocused(false)},
  {text: "doSnooze", keys: "Ctrl+Shift+S", needsMail: true, run: () => store.setDialog({kind: "snooze"})},
  {text: "steps", keys: "Ctrl+Shift+Q", needsMail: true, run: () => store.setDialog({kind: "steps"})},
  {text: "blockSender", needsMail: true, run: () => void organizer.blockSenders()},
  {text: "trustSender", needsMail: true, run: () => void organizer.trustSenders()},
  {text: "ignoreThread", keys: "Ctrl+Delete", needsMail: true, run: () => void organizer.ignoreThread()},
  {text: "cleanThread", needsMail: true, run: () => void organizer.cleanThread()},
  {text: "showSource", needsMail: true, run: () => {
    const {current} = store.getState();
    if (current !== null) store.setDialog({kind: "source", id: current});
  }},
  {text: "fuckIt", run: () => store.setDialog({kind: "broom"})},
  {text: "inboxZero", keys: "Ctrl+Shift+Z", run: store.startZero},
  {text: "organize", keys: "Ctrl+Shift+L", run: () => store.setView("organize")},
  {text: "snoozed", run: () => store.openFolder(SNOOZED)},
  {text: "newFolder", keys: "Ctrl+Shift+E", run: newFolder},
  {text: "doUndo", keys: "Ctrl+Z", run: store.undo},
  {text: "doSelectAll", keys: "Ctrl+A", run: store.selectAll},
  {text: "doRefresh", keys: "F5 F9", run: store.refresh},
  {text: "newEvent", keys: "Ctrl+Shift+A", run: () => {
    store.setPending({event: {}});
    store.setView("calendar");
  }},
  {text: "newContact", run: () => {
    store.setPending({contact: {}});
    store.setView("people");
  }},
  {text: "newTask", keys: "Ctrl+Shift+K", run: () => {
    store.setPending({task: {}});
    store.setView("tasks");
  }},
  {text: "mailToTask", needsMail: true, run: () => void taskFromMail(store.getState().current!)},
  {text: "mailToEvent", needsMail: true, run: () => void eventFromMail(store.getState().current!)},
  {text: "calendar", keys: "Ctrl+2", run: () => store.setView("calendar")},
  {text: "people", keys: "Ctrl+3", run: () => store.setView("people")},
  {text: "tasks", keys: "Ctrl+4", run: () => store.setView("tasks")},
  {text: "notes", keys: "Ctrl+5", run: () => store.setView("notes")},
  {text: "projects", keys: "Ctrl+6", run: () => store.setView("projects")},
  {text: "receipts", keys: "Ctrl+7", run: () => store.setView("receipts")},
  {text: "wrapped", run: () => store.setView("wrapped")},
  {text: "addToProject", needsMail: true, run: () => store.setDialog({kind: "project", cards: store.targets().map((id) => mailCard(getMail(id)))})},
  {text: "toReceipts", needsMail: true, run: () => void ask("receipts/change", {mail: store.getState().current!, kind: "receipt", cents: -1, currency: ""})
    .then(() => store.showToast("inReceipts"), store.showFailure)},
  {text: "mails", keys: "Ctrl+1", run: () => store.setView("mail")},
  {text: "unified", keys: "Ctrl+Shift+I", run: () => store.openFolder(UNIFIED)},
  {text: "addAccount", run: () => store.editAccount(null)},
  {text: "settings", keys: "Ctrl+,", run: () => store.setView("settings")},
  {text: "panic", keys: "F12", run: () => store.setPanic(true)},
  ...filters,
  ...panes,
  ...densities,
  ...themes,
];

export const firstKey = (command: Command): string | undefined => command.keys?.split(" ")[0];

type Key = {key: string; ctrl: boolean; shift: boolean};

const keyName = ({key, ctrl, shift}: Key) =>
  `${ctrl ? "Ctrl+" : ""}${ctrl && shift ? "Shift+" : ""}${key.length === 1 ? key.toUpperCase() : key}`;

const byKey = new Map(commands.flatMap((command) => (command.keys?.split(" ") ?? []).map((key) => [key, command] as const)));

const PAGE = 10;

const LIST_KEYS: Record<string, (extend: boolean) => void> = {
  ArrowDown: (extend) => store.step(1, extend),
  ArrowUp: (extend) => store.step(-1, extend),
  PageDown: (extend) => store.step(PAGE, extend),
  PageUp: (extend) => store.step(-PAGE, extend),
  Home: (extend) => store.step(-Infinity, extend),
  End: (extend) => store.step(Infinity, extend),
  ArrowRight: () => store.setOpen(store.getState().current, true),
  ArrowLeft: () => store.setOpen(store.getState().current, false),
};

// Single letters as in Gmail or Vim, next to the usual keys.
const next = () => store.step(1);
const previous = () => store.step(-1);
const LETTERS: Record<store.KeyStyle, Record<string, TextKey | (() => void)>> = {
  outlook: {},
  gmail: {
    j: next, k: previous, o: store.openCurrent, "/": () => store.setPalette(true), "?": () => store.setView("settings"),
    c: "writeMail", r: "reply", a: "replyAll", f: "forward", e: "doArchive", "#": "doDelete", "!": "doJunk", s: "doFlag",
    I: "doRead", U: "doUnread", b: "doSnooze", v: "doMove", l: "doLabel", m: "ignoreThread", z: "doUndo", u: store.closeReader,
  },
  vim: {
    j: next, k: previous, g: () => store.step(-Infinity), G: () => store.step(Infinity), "/": () => store.setPalette(true), ":": () => store.setPalette(true),
    o: store.openCurrent, i: "writeMail", r: "reply", R: "replyAll", f: "forward", d: "doDelete", a: "doArchive", m: "doMove", l: "doLabel",
    s: "doSnooze", "*": "doFlag", x: "doJunk", u: "doUndo", v: () => store.step(1, true), n: "doUnread",
  },
};

function letterKey({key, ctrl}: Key): boolean {
  const action = ctrl ? undefined : LETTERS[store.getState().settings.keys][key];
  if (action === undefined) return false;
  if (typeof action === "function") action();
  else commands.find((command) => command.text === action)?.run();

  return true;
}

const WORKS_IN_SETTINGS = new Set(["Ctrl+N", "Ctrl+,", "Ctrl+Shift+I", "Ctrl+1", "Ctrl+2", "Ctrl+3", "Ctrl+4", "Ctrl+5", "Ctrl+6", "Ctrl+7", "Ctrl+Shift+L", "Ctrl+Shift+A", "Ctrl+Shift+K", "F5", "F9"]);

// While you write, the keys belong to the text; only these do something else.
function composeKey(name: string): boolean {
  if (name === "Ctrl+Enter") void compose.send();
  else if (name === "Ctrl+S") void compose.saveNow();
  else return false;

  return true;
}

function escape(): boolean {
  const {dialog, palette, view, reading, accounts, zero} = store.getState();
  if (dialog) store.setDialog(null);
  else if (palette) store.setPalette(false);
  else if (closeInner()) return true;
  else if (view === "snippet") compose.closeSnippet();
  else if (view !== "mail") store.setView(view === "account" && accounts.length > 0 ? "settings" : "mail");
  else if (zero) store.stopZero();
  else if (reading) store.closeReader();
  else return false;

  return true;
}

// Returns whether the key did something. fromControl: a button has focus, so Enter is its own.
export function handleKey(event: Key, fromControl = false): boolean {
  const name = keyName(event);
  const {panic, palette, dialog, view} = store.getState();

  if (panic) {
    if (name === "F12" || name === "Escape") store.setPanic(false);

    return true; // nothing else may react behind the blur
  }
  if (name === "F12") return closeMenu(), store.setPanic(true), true;
  if (menuKey(event.key)) return true;
  if (name === "Ctrl+K" || name === "Ctrl+E") return store.setPalette(!palette), true;
  if (name === "Escape") return escape();
  if (palette || dialog) return false;
  if (view === "compose" && composeKey(name)) return true;
  if (view === "snippet") return false;
  if (view !== "mail" && !WORKS_IN_SETTINGS.has(name)) return false;

  const move = event.ctrl ? undefined : LIST_KEYS[event.key];
  if (move) return move(event.shift), true;
  if (name === "Enter" && !fromControl) return store.openCurrent(), true;

  if (view === "mail" && letterKey(event)) return true;

  const command = byKey.get(name);
  command?.run();

  return command !== undefined;
}
