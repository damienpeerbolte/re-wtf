import {useSyncExternalStore} from "react";
import type {MailEvent, Secrets} from "./bridge";
import {ask, failureOf} from "./host";
import {DEFAULT_LANG, errorKey, translator, type Lang, type TextKey, type Tone} from "./i18n";
import * as mailbox from "./mailbox";
import {searchTest} from "./query";
import {getMail, UNIFIED, type Filter, type List, type Sort} from "./mailbox";
import type {Country} from "./holidays";
import type {ThemeId} from "./themes";
import type {ContactFields, EventFields, Reminder, TaskFields, Account, AccountConfig, AccountStatus, Category, Color, Folder, FolderKind, Mail, ListItem, MailChange, PlannerStatus, OutboxItem, Snippet, Verdict, NewCard} from "./types";

export type Pane = "right" | "bottom" | "off";
export type KeyStyle = "outlook" | "gmail" | "vim";
export type Effects = "off" | "mid" | "full";

export type Settings = {
  theme: ThemeId;
  effects: Effects;
  tone: Tone;
  readFocus: boolean; // aloud
  wtf: boolean; // score how absurd a mail is
  lang: Lang;
  density: "compact" | "roomy";
  pane: Pane;
  treeWidth: number;
  listWidth: number;
  listHeight: number;
  threads: boolean; // group mail by conversation
  inboxOpens: "outlook" | "all" | "focused"; // outlook: on Focused where Outlook sorts the mail, on everything elsewhere
  favorites: string[];
  order: number[]; // accounts, the first one is the default for new mail
  undoSend: number; // seconds
  plainText: boolean; // new mail starts without formatting
  spelling: boolean;
  warnOutside: boolean; // before mail leaves your own domain
  notify: boolean;
  sound: boolean;
  quiet: [from: number, to: number]; // hours without notifications; the same twice means never
  muted: number[]; // accounts without notifications
  tray: boolean; // closing the window leaves the app running
  counter: boolean; // unread mail on the taskbar
  keys: KeyStyle;
  recent: string[]; // searches
  calendar: CalendarMode;
  hidden: number[]; // calendars that are not shown
  sideBySide: boolean; // a day with a column for every calendar
  weekNumbers: boolean;
  weekStart: 0 | 1; // Sunday or Monday
  workHours: [from: number, to: number];
  holidays: Country | "";
  secondZone: string; // shown next to the hours; empty for none
  defaultAlarm: number;
  myDay: {day: number; tasks: number[]}; // picked for that day
  favoritePeople: string[]; // addresses, or names of people without one
  collapsed: string[]; // account ids, and folder ids with FOLDED in front
};

// The one panel that can be open over the mail, besides the palette.
export type Dialog =
  | {kind: "folder" | "rename" | "place" | "drop"; folder: string}
  | {kind: "create"; account: number; parent?: string}
  | {kind: "erase"; ids: readonly number[]}
  | {kind: "search"; text: string}
  | {kind: "server"; account: number}
  | {kind: "source" | "recall"; id: number}
  | {kind: "transfer"; folder: string}
  | {kind: "project"; cards: readonly NewCard[]}
  | {kind: "projectName"; id: number}
  | {kind: "move" | "copy" | "labels" | "snooze" | "broom" | "steps" | "more"};

export type Toast = {id: number; text: TextKey; detail?: string; canUndo: boolean; action?: {text: TextKey; run: () => void; ms: number}};

export type CalendarMode = "day" | "work" | "week" | "month" | "list";
// What the calendar, people or tasks open with: something new, for example made from a mail.
export type Pending = {event?: Partial<EventFields>; task?: Partial<TaskFields>; contact?: Partial<ContactFields>; at?: number; taskId?: number; noteId?: number};

export type PlannerView = "calendar" | "people" | "tasks";
export type View = "mail" | "settings" | "account" | "compose" | "outbox" | "snippet" | "organize" | "notes" | "projects" | "receipts" | "wrapped" | PlannerView;

type State = {
  settings: Settings;
  view: View;
  editing: number | null; // the account in the account view; null adds one
  loaded: boolean; // accounts and folders are known
  accounts: readonly Account[];
  folders: readonly Folder[];
  statuses: Readonly<Record<number, AccountStatus>>;
  planners: Readonly<Record<number, PlannerStatus>>; // calendar, contacts and tasks, by account
  pending: Pending | null;
  reminders: readonly Reminder[];
  plannerRevision: number; // goes up when any of those change
  imageSenders: ReadonlySet<string>; // addresses whose remote images are always shown
  categories: readonly Category[];
  dialog: Dialog | null;
  palette: boolean;
  panic: boolean;
  folder: string;
  filter: Filter | null; // null: what the settings say for this folder
  sort: Sort;
  rows: readonly number[]; // mail ids in list order
  groups: List["groups"];
  heads: List["heads"];
  total: number;
  pinned: number;
  open: ReadonlySet<number>; // conversations shown in full
  shown: number | null; // the mail in the reader: the current one, or another from its conversation
  current: number | null;
  anchor: number | null; // where a shift-selection starts
  selected: ReadonlySet<number>;
  reading: boolean; // full-size reader when the reading pane is off
  unread: Readonly<Record<string, number>>;
  outbox: readonly OutboxItem[];
  snippets: readonly Snippet[];
  lists: readonly ListItem[]; // rules, quick steps, saved searches, cleaning up and absence
  verdicts: ReadonlyMap<string, Verdict>; // by address or @domain
  ignored: ReadonlySet<number>; // conversations that go straight to the trash
  zero: boolean; // one mail at a time, until the inbox is empty
  toast: Toast | null;
  canUndo: boolean;
  revision: number; // goes up when any mail changes
};

const SETTINGS_KEY = "settings";

export const defaults: Settings = {
  theme: "acid",
  effects: "mid",
  tone: "raw",
  readFocus: false,
  wtf: true,
  lang: DEFAULT_LANG,
  density: "roomy",
  pane: "right",
  treeWidth: 234,
  listWidth: 430,
  listHeight: 340,
  threads: true,
  inboxOpens: "outlook",
  favorites: [],
  collapsed: [],
  order: [],
  calendar: "week",
  hidden: [],
  sideBySide: false,
  weekNumbers: true,
  weekStart: 1,
  workHours: [8, 18],
  holidays: "",
  secondZone: "",
  defaultAlarm: 15,
  myDay: {day: 0, tasks: []},
  favoritePeople: [],
  undoSend: 10,
  plainText: false,
  spelling: true,
  warnOutside: false,
  notify: true,
  sound: true,
  quiet: [0, 0],
  muted: [],
  tray: false,
  counter: true,
  keys: "outlook",
  recent: [],
};

function loadSettings(): Settings {
  try {
    const {startFocused, ...saved} = JSON.parse(localStorage.getItem(SETTINGS_KEY) ?? "{}");

    return {...defaults, ...(startFocused ? {inboxOpens: "focused"} : {}), ...saved}; // startFocused: up to 0.1.2
  } catch {
    return defaults;
  }
}

const NOTHING_SELECTED = {current: null, shown: null, anchor: null, selected: new Set<number>(), reading: false};

let state: State = {
  settings: loadSettings(),
  view: "mail",
  editing: null,
  loaded: false,
  accounts: [],
  folders: [],
  statuses: {},
  planners: {},
  pending: null,
  reminders: [],
  plannerRevision: 0,
  imageSenders: new Set(),
  categories: [],
  dialog: null,
  palette: false,
  panic: false,
  folder: UNIFIED,
  filter: null,
  sort: "date",
  rows: [],
  groups: new Map(),
  heads: new Map(),
  total: 0,
  pinned: 0,
  open: new Set(),
  ...NOTHING_SELECTED,
  unread: mailbox.unreadCounts(),
  outbox: [],
  snippets: [],
  lists: [],
  verdicts: new Map(),
  ignored: new Set(),
  zero: false,
  toast: null,
  canUndo: false,
  revision: 0,
};

const listeners = new Set<() => void>();

export const getState = (): State => state;

function set(next: Partial<State>): void {
  state = {...state, ...next};
  for (const listener of [...listeners]) listener();
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);

  return () => listeners.delete(listener);
}

export function useStore<T>(select: (state: State) => T): T {
  return useSyncExternalStore(subscribe, () => select(state));
}

export const useMail = (id: number): Mail => useStore(() => getMail(id));

// ---- Settings and views ----

export function changeSettings(change: Partial<Settings>): void {
  const settings = {...state.settings, ...change};
  localStorage.setItem(SETTINGS_KEY, JSON.stringify(settings));
  set({settings});
  if (change.threads !== undefined || change.inboxOpens !== undefined) update();
}

const toggled = (list: string[], item: string) =>
  list.includes(item) ? list.filter((entry) => entry !== item) : [...list, item];

export const toggleFavorite = (folder: string) =>
  changeSettings({favorites: toggled(state.settings.favorites, folder)});
export const toggleCollapsed = (account: number) =>
  changeSettings({collapsed: toggled(state.settings.collapsed, String(account))});

const FOLDED = "folder:";
export const isFolded = (settings: Settings, folder: string) => settings.collapsed.includes(FOLDED + folder);
export const toggleFolded = (folder: string) => changeSettings({collapsed: toggled(state.settings.collapsed, FOLDED + folder)});

export const setPalette = (palette: boolean) => set({palette, dialog: null});
export const setDialog = (dialog: Dialog | null) => set({dialog, palette: false});
// The screen that takes it is opened with setView.
export const setPending = (pending: Pending | null) => set({pending});
export const setReminders = (reminders: readonly Reminder[]) => set({reminders});
export const setPanic = (panic: boolean) => set({panic, palette: false, dialog: null});
// Without an account there is no mail to show, only the screen to add one.
export const setView = (view: Exclude<View, "account">) =>
  set({view: view === "mail" && state.loaded && state.accounts.length === 0 ? "account" : view, editing: null, palette: false});
export const editAccount = (editing: number | null) => set({view: "account", editing, palette: false});

let toastId = 0;
const IMPORT_TOAST = -1; // one that stays while its numbers change

const toast = (text: TextKey, canUndo = false, detail?: string): Toast => ({id: ++toastId, text, detail, canUndo});

export const showToast = (text: TextKey, detail?: string) => set({toast: toast(text, false, detail)});
export const showFailure = (error: unknown) => set({toast: toast(errorKey(failureOf(error).code))});

export const showAction = (text: TextKey, action: NonNullable<Toast["action"]>, detail?: string) =>
  set({toast: {...toast(text, false, detail), action}});

export const setSnippets = (snippets: readonly Snippet[]) => set({snippets});

// The account goes one place up; the first one is the default.
export function raiseAccount(id: number): void {
  const order = sorted(state.accounts).map((account) => account.id);
  const at = order.indexOf(id);
  if (at < 1) return;
  order.splice(at, 1);
  order.splice(at - 1, 0, id);
  changeSettings({order});
  set({accounts: sorted(state.accounts)});
}

function sorted(accounts: readonly Account[]): Account[] {
  const place = ({id}: Account) => (state.settings.order.includes(id) ? state.settings.order.indexOf(id) : Infinity);

  return [...accounts].sort((a, b) => (place(a) === place(b) ? a.id - b.id : place(a) - place(b)));
}

export function hideToast(id: number): void {
  if (state.toast?.id === id) set({toast: null});
}

// ---- Mail coming in ----

const FLUSH_MS = 200;
const FLUSH_SIZE = 4000; // more mail at once and the window stutters
const FLUSH_SHARE = 5; // while a lot comes in, at most a fifth of the time goes into the list

let incoming = new Map<number, Mail>();
let leaving = new Set<number>();
let flushTimer: ReturnType<typeof setTimeout> | null = null;
let flushCost = 0;

// Changes the host has not stored yet; news sent before that may not undo them on screen.
const unsaved = new Map<number, {change: MailChange; count: number}>();

// Called with new mail once it is in the list.
export const alarms = new Set<(items: readonly Reminder[]) => void>();
export const arrivals = new Set<(ids: readonly number[], snoozed: boolean) => void>();

export function receive(event: MailEvent): void {
  if (event.type === "mails/put") {
    for (const mail of event.mails) {
      incoming.set(mail.id, mail);
      leaving.delete(mail.id);
    }
    if (incoming.size >= FLUSH_SIZE) flush();
    else flushSoon();
  } else if (event.type === "mails/remove") {
    for (const id of event.ids) {
      leaving.add(id);
      incoming.delete(id);
    }
    flushSoon();
  } else if (event.type === "mails/loaded") {
    flush();
  } else if (event.type === "mails/new") {
    flush();
    for (const listener of arrivals) listener(event.ids, event.snoozed === true);
  } else if (event.type === "folders") {
    setFolders([...state.folders.filter((folder) => folder.account !== event.account), ...event.folders]);
  } else if (event.type === "account/status") {
    const {type: _, id, ...status} = event;
    set({statuses: {...state.statuses, [id]: status}});
  } else if (event.type === "planner/status") {
    set({planners: {...state.planners, [event.account]: event}});
  } else if (event.type === "planner/reminders") {
    set({reminders: event.items});
    for (const heard of alarms) heard(event.items);
  } else if (event.type === "planner/changed") {
    set({plannerRevision: state.plannerRevision + 1});
  } else if (event.type === "outbox") {
    set({outbox: event.items});
  } else if (event.type === "outbox/sent") {
    showToast("sentMail", event.subject);
  } else if (event.type === "outbox/failed") {
    showToast("notSent", event.subject);
  } else if (event.type === "outbox/notKept") {
    showToast("sentNotKept");
  } else if (event.type === "import/progress") {
    const detail = `${event.done} / ${event.total}`;
    const action = {text: "stopImport", run: () => void ask("import/stop", undefined), ms: 600_000} as const;
    set({toast: {...toast("importing", false, detail), id: IMPORT_TOAST, action}});
  } else if (event.type === "import/done") {
    const {added, skipped, failed} = event;
    const counts: Record<string, number> = {added, skipped, failed};
    const detail = translator(state.settings.lang, state.settings.tone)("importResult").replace(/\{(\w+)\}/g, (all, name: string) => String(counts[name] ?? all));
    const text = event.problem ? "importBroke" : event.stopped ? "importStopped" : "importDone";
    set({toast: {...toast(text, false, detail), action: {text: "close", run: () => {}, ms: 60_000}}});
  } else if (event.type === "mails/refused") {
    set({toast: toast("refusedByServer")});
  } else {
    set({toast: toast(errorKey(event.code))});
  }
}

function flushSoon(): void {
  flushTimer ??= setTimeout(flush, Math.max(FLUSH_MS, flushCost * FLUSH_SHARE));
}

function flush(): void {
  if (flushTimer !== null) clearTimeout(flushTimer);
  flushTimer = null;
  const started = Date.now();
  for (const [id, {change}] of unsaved) {
    const mail = incoming.get(id);
    if (mail) incoming.set(id, {...mail, ...change});
  }
  const tab = mailbox.tabOf(state.folder);
  const arrived = tab !== null && [...incoming.values()].some(({id, folder}) => folder === tab.inbox && !mailbox.hasMail(id));
  mailbox.apply(incoming.values(), leaving);
  incoming = new Map();
  leaving = new Set();
  update();
  flushCost = Date.now() - started;
  if (tab && arrived) void openTab(tab.tab, tab.inbox);
}

let hidden = new Set<number>(); // moved away from a list that is not about one folder

// Focused and Other fall away while no account in the folder uses them.
export function filterOf({folder, filter: chosen, settings: {inboxOpens}}: State): Filter {
  const focused = inboxOpens === "focused" ? isInbox(folder) : inboxOpens === "outlook" && mailbox.isOutlookFocused(folder);
  const filter = chosen ?? (focused ? "focused" : "all");

  return (filter === "focused" || filter === "other") && !mailbox.hasSplit(folder) ? "all" : filter;
}

const listNow = (keep?: ReadonlySet<number>): List =>
  mailbox.listMails({...state, filter: filterOf(state), threads: state.settings.threads, keep, hide: hidden});

// Rebuilds the list after mail came or went, and drops selected mail that is gone.
function update(next: Partial<State> = {}): void {
  // Mail you read stays in Unread, but what turns out to be Other must leave Focused.
  const keep = ["all", "focused", "other"].includes(filterOf(state)) ? undefined : new Set([...state.rows, ...state.heads.keys()]);
  const list = listNow(keep);
  const {rows} = list;
  let selection: Partial<State> = {};
  if (state.selected.size > 0) {
    const lookup = state.selected.size > 8 ? new Set(rows) : null;
    const isRow = (id: number) => (lookup ? lookup.has(id) : rows.includes(id));
    // A newer mail can take over the row of its conversation; the selection goes along, the reader stays.
    const rowOf = (id: number) => (isRow(id) ? id : (list.heads.get(id) ?? -1));
    const selected = new Set([...state.selected].map(rowOf).filter(isRow));
    if (selected.size === 0) selection = NOTHING_SELECTED;
    else if (selected.size < state.selected.size || [...selected].some((id) => !state.selected.has(id))) {
      const row = state.current === null ? -1 : rowOf(state.current);
      const current = selected.has(row) ? row : [...selected][0];
      const stays = row === current && state.shown !== null && mailbox.hasMail(state.shown);
      selection = {selected, current, anchor: current, shown: stays ? state.shown : current};
    } else if (state.shown !== null && !mailbox.hasMail(state.shown)) selection = {shown: state.current};
  }
  set({...list, unread: mailbox.unreadCounts(), revision: state.revision + 1, ...selection, ...next});
}

// ---- Accounts ----

function setFolders(folders: readonly Folder[]): void {
  mailbox.setFolders(folders);
  update({folders});
}

export async function load(): Promise<void> {
  try {
    const [outbox, snippets, order] = await Promise.all([ask("outbox/list", undefined), ask("snippet/list", undefined), ask("organize/load", undefined)]);
    const {accounts, folders, statuses, imageSenders, categories, focusSenders} = await ask("app/load", undefined);
    mailbox.setFolders(folders);
    mailbox.setFocusSenders(focusSenders);
    mailbox.setAccounts(accounts);
    update({
      accounts: sorted(accounts),
      outbox,
      snippets,
      lists: order.lists,
      verdicts: new Map(order.verdicts.map(({address, verdict}) => [address, verdict])),
      ignored: new Set(order.ignored),
      categories,
      folders,
      statuses: {...Object.fromEntries(statuses.map(({id, ...status}) => [id, status])), ...state.statuses},
      imageSenders: new Set(imageSenders),
      loaded: true,
      ...(accounts.length === 0 ? {view: "account", editing: null} : {}),
    });
  } catch (error) {
    showFailure(error);
  }
}

export async function saveAccount(id: number | null, config: AccountConfig, secrets: Partial<Secrets> = {}): Promise<void> {
  const saved = await ask("account/save", {id: id ?? undefined, config, ...secrets});
  const account = {id: saved.id, config};
  const accounts = id === null ? [...state.accounts, account] : state.accounts.map((entry) => (entry.id === id ? account : entry));
  mailbox.setAccounts(accounts);
  update({accounts});
}

// Lets Gmail search, with everything its own search box understands.
export const searchGmail = (account: number, text: string) => searchAt("mails/searchGmail", account, text);

let tabAsked = 0;

// Only Google knows what is in which tab, so it is asked each time.
export async function openTab(tab: mailbox.GmailTab, inbox: string): Promise<void> {
  const account = state.folders.find(({id}) => id === inbox)?.account;
  if (account === undefined) return;
  const asked = ++tabAsked, {folder, view} = state;
  const target = mailbox.tabFolder(tab, inbox);
  const again = folder === target; // new mail came in while it is open
  if (!again) set({toast: toast("askingGoogle")});
  try {
    const ids = await ask("mails/searchGmail", {account, folder: inbox, text: tab === "important" ? "is:important" : `category:${tab}`});
    if (asked !== tabAsked || state.folder !== folder || state.view !== view) return; // you went on with something else
    mailbox.setTabMail(ids);
    if (again) update();
    else openFolder(target);
  } catch (error) {
    if (!again) showFailure(error);
  }
}

// Every other server looks through the text of all mail, also what is not on this computer yet.
export const searchServer = (account: number, text: string) => searchAt("mails/searchServer", account, text);

async function searchAt(query: "mails/searchGmail" | "mails/searchServer", account: number, text: string): Promise<void> {
  const {folder, view} = state;
  set({toast: toast(query === "mails/searchGmail" ? "askingGoogle" : "askingServer")});
  try {
    const ids = await ask(query, {account, text});
    if (state.folder !== folder || state.view !== view) return; // you went on with something else
    const found = new Set(ids);
    openFolder(mailbox.searchFolder(text, ({id}) => found.has(id)));
  } catch (error) {
    showFailure(error);
  }
}

const MAX_RECENT = 8;

// Every mail that fits, in the search language of query.ts. The name is what the list is called.
export async function runSearch(text: string, name = text): Promise<void> {
  const typed = text.trim();
  if (typed === "") return;
  if (name === text) changeSettings({recent: [typed, ...state.settings.recent.filter((entry) => entry !== typed)].slice(0, MAX_RECENT)});
  try {
    openFolder(mailbox.searchFolder(name, await searchTest(typed)));
  } catch (error) {
    showFailure(error);
  }
}

export async function removeAccount(id: number): Promise<void> {
  try {
    await ask("account/remove", {id});
  } catch (error) {
    return showFailure(error);
  }
  for (const mail of mailbox.idsOfAccount(id)) leaving.add(mail);
  for (const mail of [...incoming.values()]) if (mail.account === id) incoming.delete(mail.id);
  flush();
  const accounts = state.accounts.filter((account) => account.id !== id);
  const {[id]: _, ...planners} = state.planners;
  const folders = state.folders.filter((folder) => folder.account !== id);
  mailbox.setFolders(folders);
  lastChange = null;
  update({accounts, folders, planners, plannerRevision: state.plannerRevision + 1, canUndo: false, folder: UNIFIED, filter: null});
  update(); // the rows of the folder just chosen
  if (accounts.length === 0) editAccount(null);
}

export async function allowImages(address: string): Promise<void> {
  set({imageSenders: new Set([...state.imageSenders, address])});
  await ask("images/allow", {address}).catch(showFailure);
}

// ---- List and selection ----

function showList(folder: string, filter: Filter | null, sort: Sort): void {
  hidden = new Set();
  state = {...state, folder, filter, sort, open: new Set()};
  set({...listNow(), ...NOTHING_SELECTED, zero: false, view: "mail", editing: null, palette: false, dialog: null});
}

export const isGmail = ({config}: Account) => config.signIn?.provider === "google" || /\.(gmail|googlemail)\.com$/.test(config.imap.host);

// The Gmail inbox that is open, also when one of its tabs is.
export function gmailInbox({folder, folders, accounts}: State): string | null {
  const inbox = mailbox.tabOf(folder)?.inbox ?? folder;
  const found = folders.find(({id, kind}) => id === inbox && kind === "inbox");
  const account = accounts.find(({id}) => id === found?.account);

  return account && isGmail(account) ? inbox : null;
}

export const isInbox = (folder: string) =>
  folder === UNIFIED || state.folders.some((entry) => entry.id === folder && entry.kind === "inbox");

export const openFolder = (folder: string) => showList(folder, null, state.sort);
export const setFilter = (filter: Filter) => showList(state.folder, filter, state.sort);
export const setSort = (sort: Sort) => showList(state.folder, state.filter, sort);

// Asks every account for new mail, and lets go of rows that no longer pass the filter.
export function refresh(): void {
  const list = listNow();
  const kept = state.current !== null && list.rows.includes(state.current);
  set({...list, ...(kept ? {} : NOTHING_SELECTED), toast: toast("checking")});
  ask("sync/now", undefined).catch(showFailure);
}

export function selectMail(id: number, mode: "single" | "toggle" | "range" = "single"): void {
  if (mode === "toggle") {
    const selected = new Set(state.selected);
    if (!selected.delete(id)) selected.add(id);
    const current = selected.has(id) ? id : ([...selected].pop() ?? null);
    set({selected, current, shown: current, anchor: id});

    return;
  }

  if (mode === "range" && state.anchor !== null) {
    const from = state.rows.indexOf(state.anchor);
    const to = state.rows.indexOf(id);
    set({selected: new Set(state.rows.slice(Math.min(from, to), Math.max(from, to) + 1)), current: id, shown: id});

    return;
  }

  set({current: id, shown: id, anchor: id, selected: new Set([id])});
  if (getMail(id).unread && state.settings.pane !== "off") patch([id], {unread: false});
}

// Puts another mail of the conversation in the reader; the list stays as it is.
export function show(id: number): void {
  set({shown: id});
  if (getMail(id).unread) patch([id], {unread: false});
}

export function setOpen(id: number | null, open: boolean): void {
  if (id === null) return;
  const head = state.heads.get(id) ?? id;
  const {thread} = getMail(head);
  if (!state.groups.has(head) || state.open.has(thread) === open) return;
  const next = new Set(state.open);
  if (open) next.add(thread);
  else next.delete(thread);
  set({open: next});
  update();
}

// The mail a command works on: a closed conversation counts as all of its mail in this list.
export const targets = (): number[] =>
  [...state.selected].flatMap((id) => {
    const group = state.groups.get(id);

    return group && !state.open.has(getMail(id).thread) ? [...group] : [id];
  });

export function selectAll(): void {
  if (state.rows.length === 0) return;
  set({selected: new Set(state.rows), current: state.current ?? state.rows[0], anchor: state.rows[0]});
}

export function step(delta: number, extend = false): void {
  const {rows, current} = state;
  if (rows.length === 0) return;
  const index = current === null ? -1 : rows.indexOf(current);
  const next = index < 0 ? 0 : Math.max(0, Math.min(rows.length - 1, index + delta));
  selectMail(rows[next], extend ? "range" : "single");
}

export function openCurrent(): void {
  if (state.current === null || state.settings.pane !== "off") return;
  set({reading: true});
  if (getMail(state.current).unread) patch([state.current], {unread: false});
}

export const closeReader = () => set({reading: false});

export function revealMail(id: number): void {
  if (!mailbox.hasMail(id)) return;
  openFolder(getMail(id).folder);
  selectMail(id);
  openCurrent();
}

// ---- Changing mail ----

// Shown at once; the host stores it and passes it on to the server when it can.
function save(changes: MailChange[]): void {
  mailbox.change(changes);
  for (const change of changes) {
    const before = unsaved.get(change.id);
    unsaved.set(change.id, {change: {...before?.change, ...change}, count: (before?.count ?? 0) + 1});
  }
  ask("mails/change", {changes})
    .catch(showFailure)
    .finally(() => {
      for (const {id} of changes) {
        const entry = unsaved.get(id);
        if (entry && --entry.count === 0) unsaved.delete(id);
      }
    });
}

function patch(ids: Iterable<number>, change: Omit<MailChange, "id">): void {
  save([...ids].map((id) => ({id, ...change})));
  set({unread: mailbox.unreadCounts(), revision: state.revision + 1});
}

export const setUnread = (unread: boolean) => patch(targets(), {unread});

// Sets the mark on all selected mail, or clears it when all of it has it already.
function toggleMark(mark: "flagged" | "pinned"): void {
  const ids = targets();
  const value = !ids.every((id) => getMail(id)[mark]);
  patch(ids, {[mark]: value});
}

export const toggleFlag = () => toggleMark("flagged");

export function togglePin(): void {
  toggleMark("pinned");
  update();
}

let lastChange: readonly MailChange[] | null = null; // what puts the mail back as it was

const MOVED = {archive: "archived", trash: "deleted", spam: "junked"} as const satisfies Partial<Record<FolderKind, TextKey>>;

export function moveSelected(kind: keyof typeof MOVED): void {
  if (state.selected.size === 0) return;
  const mails = targets().map(getMail);
  const goal = new Map(state.folders.filter((folder) => folder.kind === kind).map((folder) => [folder.account, folder.id]));
  const moving = mails.filter((mail) => goal.has(mail.account) && goal.get(mail.account) !== mail.folder);
  if (moving.length > 0) return move(moving, (mail) => goal.get(mail.account)!, MOVED[kind]);
  // Deleting what is in the trash already is for good, so that asks first.
  if (kind === "trash" && mails.every((mail) => goal.has(mail.account))) return askErase(mails.map((mail) => mail.id));
  set({toast: toast(mails.every((mail) => goal.has(mail.account)) ? "alreadyThere" : "noSuchFolder")});
}

export function moveTo(folder: Folder): void {
  const strangers = targets().map(getMail).filter((mail) => mail.account !== folder.account);
  if (strangers.length > 0) return void transferTo(folder, strangers);
  const moving = targets().map(getMail).filter((mail) => mail.account === folder.account && mail.folder !== folder.id);
  if (moving.length === 0) set({toast: toast("alreadyThere")});
  else move(moving, () => folder.id, "moved");
}

// The copies come in from the server.
export async function copyTo(folder: Folder): Promise<void> {
  const strangers = targets().filter((id) => getMail(id).account !== folder.account);
  if (strangers.length > 0) await ask("mails/transfer", {ids: strangers, folder: folder.id});
  const ids = targets().filter((id) => getMail(id).account === folder.account);
  if (ids.length > 0) await ask("mails/copy", {ids, account: folder.account, folder: folder.id});
  set({toast: toast("copied")});
}

// To another account: copied first, and only when all of it arrived the originals go to the trash.
async function transferTo(folder: Folder, mails: readonly Mail[]): Promise<void> {
  set({toast: toast("transferring")});
  try {
    await ask("mails/transfer", {ids: mails.map(({id}) => id), folder: folder.id});
  } catch (error) {
    return showFailure(error);
  }
  const trash = folderOf("trash");
  const old = mails.filter((mail) => mailbox.hasMail(mail.id) && trash(mail));
  move(old, (mail) => trash(mail)!, "moved");
}

function move(mails: readonly Mail[], goal: (mail: Mail) => string, text: TextKey): void {
  changeMail(mails.map((mail) => ({id: mail.id, folder: goal(mail)})), text);
}

// Any mix of changes that one undo takes back. Mail that moves or goes to sleep leaves the list.
export function changeMail(wanted: readonly MailChange[], text: TextKey, detail?: string): void {
  const changes = wanted.filter(({id}) => mailbox.hasMail(id));
  const gone = new Set(changes.filter((change) => change.folder !== undefined || (change.snoozed ?? 0) > 0).map(({id}) => id));
  const first = state.rows.findIndex((id) => gone.has(id));
  lastChange = changes.map((change) => {
    const mail = getMail(change.id);
    const before = Object.keys(change).filter((key) => key !== "id").map((key) => [key, mail[key as keyof Mail]]);

    return {id: change.id, ...Object.fromEntries(before)};
  });
  hidden = new Set([...hidden, ...gone]);
  save([...changes]);
  update({...(first >= 0 ? NOTHING_SELECTED : {}), canUndo: true, toast: toast(text, true, detail)});
  if (first >= 0) selectNear(first);
}

// Where the archive, trash or junk of the mail's account is.
export function folderOf(kind: FolderKind): (mail: Mail) => string | undefined {
  const goal = new Map(state.folders.filter((folder) => folder.kind === kind).map((folder) => [folder.account, folder.id]));

  return (mail) => goal.get(mail.account);
}

function selectNear(index: number): void {
  if (state.rows.length > 0) selectMail(state.rows[Math.max(0, Math.min(index, state.rows.length - 1))]);
}

export function undo(): void {
  const moves = lastChange?.filter(({id}) => mailbox.hasMail(id)) ?? [];
  lastChange = null;
  if (moves.length === 0) {
    set({canUndo: false, toast: toast("nothingToUndo")});

    return;
  }

  hidden = new Set();
  save([...moves]);
  update({...NOTHING_SELECTED, canUndo: false, toast: toast("undone")});
  const row = moves.map(({id}) => state.heads.get(id) ?? id).find((id) => state.rows.includes(id));
  if (row !== undefined) selectMail(row);
}

// ---- Deleting for good ----

const canErase = (id: number) => {
  const folder = state.folders.find((entry) => entry.id === getMail(id).folder);

  return folder?.kind === "trash" || folder?.kind === "spam";
};

export function askErase(ids: readonly number[]): void {
  const allowed = ids.filter(canErase);
  if (allowed.length > 0) setDialog({kind: "erase", ids: allowed});
  else set({toast: toast("nothingToErase")});
}

export async function erase(ids: readonly number[]): Promise<void> {
  const first = state.rows.findIndex((id) => ids.includes(id));
  await ask("mails/delete", {ids: ids.filter(mailbox.hasMail)});
  for (const id of ids) {
    leaving.add(id);
    incoming.delete(id);
  }
  flush();
  set({toast: toast("erased")});
  if (state.current === null && first >= 0) selectNear(first);
}

// ---- Categories ----

// Puts the category on all selected mail, or takes it off when all of it has it already.
export function toggleLabel(keyword: string): void {
  const mails = targets().map(getMail);
  const remove = mails.every((mail) => mailbox.labelsOf(mail).includes(keyword));
  const changes = mails.map((mail) => {
    const others = mailbox.labelsOf(mail).filter((label) => label !== keyword);

    return {id: mail.id, labels: (remove ? others : [...others, keyword]).join(" ")};
  });
  save(changes);
  set({revision: state.revision + 1});
}

export async function saveCategory(category: {id?: number; name: string; color: Color}): Promise<void> {
  await ask("category/save", category).then((categories) => set({categories}), showFailure);
}

export async function removeCategory(id: number): Promise<void> {
  await ask("category/remove", {id}).then((categories) => set({categories}), showFailure);
}

// ---- Focused inbox ----

export function setFocused(focused: boolean): void {
  const addresses = new Set(targets().map((id) => getMail(id).address).filter(Boolean));
  for (const address of addresses) {
    mailbox.setFocusSender(address, focused);
    ask("focus/set", {address, focused}).catch(showFailure);
  }
  // Not update(): that would keep the mail in the half it just left.
  const first = state.current === null ? 0 : state.rows.indexOf(state.current);
  const list = listNow();
  const stays = state.current !== null && list.rows.includes(state.current);
  set({...list, ...(stays ? {} : NOTHING_SELECTED), revision: state.revision + 1, toast: toast(focused ? "nowFocused" : "nowOther")});
  if (!stays) selectNear(first);
}

// ---- Order in the mail; organizer.ts has the rest ----

export const setLists = (lists: readonly ListItem[]) => set({lists});
export const setVerdicts = (verdicts: ReadonlyMap<string, Verdict>) => set({verdicts});
export const setIgnored = (ignored: ReadonlySet<number>) => set({ignored});

// Every inbox, oldest first, with only the reader on screen.
export function startZero(): void {
  showList(UNIFIED, "all", "oldest");
  set({zero: true});
  selectNear(0);
}
export const stopZero = () => showList(UNIFIED, "all", "date");
