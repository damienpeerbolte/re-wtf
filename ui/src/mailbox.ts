// Everything the host told us about mail, kept outside React so 50,000 mails stay cheap.
import type {FocusSender, Folder, Mail, MailChange} from "./types";

export const UNIFIED = "unified";

export type Filter = "all" | "unread" | "flagged" | "attachment" | "toMe" | "focused" | "other";
export type Sort = "date" | "oldest" | "sender" | "subject";
type Counts = Readonly<Record<string, number>>;

const mails = new Map<number, Mail>();
const crowd = new Map<number, number>(); // conversation -> how much mail, only from two up
const alone = new Set<number>(); // conversations of one mail
let newestFirst: number[] = [];
let inboxes = new Set<string>();
let unread: Record<string, number> = {[UNIFIED]: 0};
let focusSenders = new Map<string, boolean>(); // what the user chose for a sender

export const getMail = (id: number): Mail => mails.get(id)!;
export const hasMail = (id: number): boolean => mails.has(id);
export const allMails = (): readonly number[] => newestFirst;
export const unreadCounts = (): Counts => ({...unread});

// ---- Pseudo folders ----

const PERSON = "person:"; // everything from one address
const SEARCH = "search:"; // the outcome of a search
const LABEL = "label:"; // everything in one category
export const SNOOZED = "snoozed";
let search: {text: string; test: (mail: Mail) => boolean} = {text: "", test: () => false};

export const personFolder = (address: string) => PERSON + address;
export const personOf = (folder: string) => (folder.startsWith(PERSON) ? folder.slice(PERSON.length) : null);
export const searchOf = (folder: string) => (folder.startsWith(SEARCH) ? folder.slice(SEARCH.length) : null);

export const labelFolder = (keyword: string) => LABEL + keyword;
export const labelOf = (folder: string) => (folder.startsWith(LABEL) ? folder.slice(LABEL.length) : null);

export function searchFolder(text: string, test: (mail: Mail) => boolean): string {
  search = {text, test};

  return SEARCH + text;
}

// ---- Snooze ----

export const isHidden = (mail: Mail) => mail.snoozed > 0;
// Mail that came back goes to the top as if it had just arrived.
export const when = (mail: Mail) => (mail.snoozed < 0 ? Math.max(mail.date, -mail.snoozed) : mail.date);

// ---- Focused inbox ----

export const setFocusSenders = (senders: readonly FocusSender[]) => {
  focusSenders = new Map(senders.map(({address, focused}) => [address.toLowerCase(), focused]));
};
export const setFocusSender = (address: string, focused: boolean) => focusSenders.set(address.toLowerCase(), focused);
export const isFocused = (mail: Mail): boolean => focusSenders.get(mail.address.toLowerCase()) ?? !mail.bulk;

// ---- Labels ----

export const labelsOf = (mail: Mail): string[] => mail.labels.split(" ").filter(Boolean);

// ---- Changes ----

function count(mail: Mail | undefined, by: 1 | -1): void {
  if (!mail?.unread || isHidden(mail)) return;
  unread[mail.folder] = (unread[mail.folder] ?? 0) + by;
  if (inboxes.has(mail.folder)) unread[UNIFIED] += by;
}

// Most mail is no conversation at all. Knowing which is saves the lists nearly all their work.
function join(thread: number): void {
  const size = crowd.get(thread);
  if (thread === 0) return;
  if (size !== undefined) crowd.set(thread, size + 1);
  else if (alone.delete(thread)) crowd.set(thread, 2);
  else alone.add(thread);
}

function leave(thread: number): void {
  const size = crowd.get(thread);
  if (size === undefined) alone.delete(thread);
  else if (size > 2) crowd.set(thread, size - 1);
  else {
    crowd.delete(thread);
    alone.add(thread);
  }
}

function put(id: number, mail: Mail): void {
  const old = mails.get(id);
  if (old?.thread !== mail.thread) {
    if (old) leave(old.thread);
    join(mail.thread);
  }
  count(old, -1);
  count(mail, 1);
  mails.set(id, mail);
}

export function setFolders(folders: readonly Folder[]): void {
  inboxes = new Set(folders.filter((folder) => folder.kind === "inbox").map((folder) => folder.id));
  unread = {[UNIFIED]: 0};
  for (const mail of mails.values()) count(mail, 1);
}

export function change(changes: readonly MailChange[]): void {
  const elsewhere: Mail[] = []; // at another place in the order now
  for (const next of changes) {
    const mail = mails.get(next.id);
    if (!mail) continue;
    const changed = {...mail, ...next};
    if (when(changed) === when(mail)) put(next.id, changed);
    else elsewhere.push(changed);
  }
  if (elsewhere.length > 0) apply(elsewhere, new Set());
}

const newer = (a: number, b: number) => when(mails.get(b)!) - when(mails.get(a)!) || b - a;

// Takes in a batch from the host. Merging keeps this fast however much mail there is.
export function apply(incoming: Iterable<Mail>, leaving: ReadonlySet<number>): void {
  const moved = new Set<number>(leaving); // no longer at its place in the order
  const added: number[] = [];
  for (const mail of incoming) {
    const old = mails.get(mail.id);
    if (!old || when(old) !== when(mail)) {
      added.push(mail.id);
      if (old) moved.add(mail.id);
    }
    put(mail.id, mail);
  }
  for (const id of leaving) {
    const mail = mails.get(id);
    if (!mail) continue;
    count(mail, -1);
    leave(mail.thread);
    mails.delete(id);
  }
  if (added.length === 0 && moved.size === 0) return;

  const kept = moved.size > 0 ? newestFirst.filter((id) => !moved.has(id)) : newestFirst;
  // The host sends the newest first, so there is usually nothing to sort.
  if (added.some((id, index) => index > 0 && newer(added[index - 1], id) > 0)) added.sort(newer);
  if (kept.length === 0 || added.length === 0 || newer(kept[kept.length - 1], added[0]) < 0) {
    newestFirst = [...kept, ...added];

    return;
  }
  const merged: number[] = [];
  let next = 0;
  for (const id of added) {
    while (next < kept.length && newer(kept[next], id) < 0) merged.push(kept[next++]);
    merged.push(id);
  }
  while (next < kept.length) merged.push(kept[next++]);
  newestFirst = merged;
}

export const idsOfAccount = (account: number): number[] => newestFirst.filter((id) => mails.get(id)!.account === account);

// ---- Lists ----

const FILTERS: Record<Filter, (mail: Mail) => boolean> = {
  all: () => true,
  unread: (mail) => mail.unread,
  flagged: (mail) => mail.flagged,
  attachment: (mail) => mail.attachments,
  toMe: (mail) => mail.toMe,
  focused: isFocused,
  other: (mail) => !isFocused(mail),
};

function folderTest(folder: string): (mail: Mail) => boolean {
  const person = personOf(folder);
  if (person !== null) return (mail) => mail.address === person;
  if (folder === SNOOZED) return isHidden;
  if (searchOf(folder) !== null) return search.test;
  const label = labelOf(folder);
  if (label !== null) return (mail) => labelsOf(mail).includes(label);
  if (folder === UNIFIED) return (mail) => inboxes.has(mail.folder);

  return (mail) => mail.folder === folder;
}

function sortByText(ids: number[], key: (mail: Mail) => string): number[] {
  const keyed = ids.map((id) => ({id, text: key(getMail(id)).toLowerCase()}));
  keyed.sort((a, b) => (a.text < b.text ? -1 : a.text > b.text ? 1 : 0));

  return keyed.map((entry) => entry.id);
}

export type View = {
  folder: string;
  filter: Filter;
  sort: Sort;
  threads: boolean; // group conversations
  open: ReadonlySet<number>; // conversations of which every mail has its own row
  keep?: ReadonlySet<number>; // mail that stays although it no longer passes the filter, such as unread mail you just read
  hide?: ReadonlySet<number>; // mail you just moved away, for lists that are not about one folder
};

export type List = {
  rows: number[]; // mail ids; a conversation shows its newest mail
  groups: ReadonlyMap<number, readonly number[]>; // that newest mail -> all mail of the conversation in this list
  heads: ReadonlyMap<number, number>; // the other mail of a conversation -> the newest
  total: number; // how much mail, conversations counted in full
  pinned: number; // how many rows at the top are pinned
};

const NO_GROUPS = {groups: new Map<number, readonly number[]>(), heads: new Map<number, number>()};

function groupThreads(ids: readonly number[]): Omit<List, "pinned" | "total"> {
  const rows: number[] = [];
  const newest = new Map<number, number>();
  const groups = new Map<number, number[]>();
  const heads = new Map<number, number>();
  for (const id of ids) {
    const {thread} = getMail(id);
    if (!crowd.has(thread)) {
      rows.push(id);
      continue;
    }
    const head = newest.get(thread);
    if (head === undefined) {
      rows.push(id);
      newest.set(thread, id);
      continue;
    }
    heads.set(id, head);
    const group = groups.get(head);
    if (group) group.push(id);
    else groups.set(head, [head, id]);
  }

  return {rows, groups, heads};
}

export function listMails({folder, filter, sort, threads, open, keep, hide}: View): List {
  const isIn = folderTest(folder);
  const anyway = folder === SNOOZED || searchOf(folder) !== null; // elsewhere, snoozed mail stays out of sight
  const inFolder = (mail: Mail) => isIn(mail) && (anyway || !isHidden(mail));
  const passes = FILTERS[filter];
  let anyPinned = false;
  const ids = newestFirst.filter((id) => {
    const mail = mails.get(id)!;
    if (!inFolder(mail) || !(passes(mail) || keep?.has(id)) || hide?.has(id)) return false;
    if (mail.pinned) anyPinned = true;

    return true;
  });
  if (sort === "sender") return {rows: sortByText(ids, (mail) => mail.from), ...NO_GROUPS, total: ids.length, pinned: 0};
  if (sort === "subject") {
    return {rows: sortByText(ids, (mail) => mail.subject.replace(/^((re|fw|fwd):\s*)+/i, "")), ...NO_GROUPS, total: ids.length, pinned: 0};
  }

  const {rows: found, groups, heads} = threads ? groupThreads(ids) : {rows: ids, ...NO_GROUPS};
  if (sort === "oldest") found.reverse();
  const isOpen = (id: number) => groups.has(id) && open.has(getMail(id).thread);
  const spread = (rows: number[]) =>
    open.size === 0 || groups.size === 0 ? rows : rows.flatMap((id) => (isOpen(id) ? [...groups.get(id)!] : [id]));
  const isPinned = (id: number) => groups.get(id)?.some((member) => getMail(member).pinned) ?? getMail(id).pinned;
  const pinned = sort === "date" && anyPinned ? found.filter(isPinned) : [];
  if (pinned.length === 0) return {rows: spread(found), groups, heads, total: ids.length, pinned: 0};
  const top = spread(pinned);

  return {rows: [...top, ...spread(found.filter((id) => !isPinned(id)))], groups, heads, total: ids.length, pinned: top.length};
}

// The whole conversation, wherever its mail is, oldest first.
export function conversation(id: number): number[] {
  const {thread} = getMail(id);

  return !crowd.has(thread) ? [id] : newestFirst.filter((other) => getMail(other).thread === thread).reverse();
}

export const idsIn = (folder: string): number[] => newestFirst.filter((id) => getMail(id).folder === folder);
