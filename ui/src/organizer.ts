// Rules, quick steps, senders, snoozing and the other ways to keep order. The host runs the rules.
import {ask} from "./host";
import {startOfDay, type TextKey} from "./i18n";
import * as mailbox from "./mailbox";
import {getMail} from "./mailbox";
import {
  allowImages, changeMail, folderOf, getState, moveSelected, setIgnored, setLists, setVerdicts, showFailure, showToast, targets,
} from "./store";
import type {Act, ListData, ListItem, ListKind, Mail, MailChange, Verdict} from "./types";

export type ItemOf<K extends ListKind> = Extract<ListItem, {kind: K}>;

export const listOf = <K extends ListKind>(lists: readonly ListItem[], kind: K) =>
  lists.filter((item): item is ItemOf<K> => item.kind === kind);

// ---- Lists ----

export async function saveItem<K extends ListKind>(kind: K, data: ListData[K], id?: number): Promise<number> {
  const saved = await ask("organize/save", {kind, id, data});
  const item = {id: saved.id, kind, data} as ListItem;
  const {lists} = getState();
  setLists(id === undefined ? [...lists, item] : lists.map((entry) => (entry.id === id ? item : entry)));

  return saved.id;
}

export async function removeItem(id: number): Promise<void> {
  await ask("organize/remove", {id}).then(() => setLists(getState().lists.filter((entry) => entry.id !== id)), showFailure);
}

// Rules run from top to bottom.
export async function raiseItem(id: number): Promise<void> {
  const {lists} = getState();
  const kind = lists.find((entry) => entry.id === id)?.kind;
  const same = lists.filter((entry) => entry.kind === kind);
  const at = same.findIndex((entry) => entry.id === id);
  if (at < 1) return;
  [same[at - 1], same[at]] = [same[at], same[at - 1]];
  setLists([...lists.filter((entry) => entry.kind !== kind), ...same]);
  await ask("organize/order", {ids: same.map((entry) => entry.id)}).catch(showFailure);
}

export async function runRule(rule: number, folder: string): Promise<void> {
  try {
    const {changes} = await ask("organize/run", {rule, folder});
    if (changes.length === 0) showToast("ruleNothing");
    else changeMail(changes, "ruleRan", String(changes.length));
  } catch (error) {
    showFailure(error);
  }
}

// ---- Quick steps ----

function changeFor(mail: Mail, acts: readonly Act[]): MailChange {
  const change: MailChange = {id: mail.id};
  const go = (folder: string | undefined) => {
    if (folder !== undefined && folder !== mail.folder) change.folder = folder;
  };
  for (const {kind, value = ""} of acts) {
    switch (kind) {
      case "read": change.unread = false; break;
      case "flag": change.flagged = true; break;
      case "pin": change.pinned = true; break;
      case "label": change.labels = [...new Set([...mailbox.labelsOf({...mail, ...change}), value])].join(" "); break;
      case "move": {
        // A folder belongs to one account; mail of another one stays where it is.
        if (getState().folders.some((folder) => folder.id === value && folder.account === mail.account)) go(value);
        break;
      }
      case "delete": go(folderOf("trash")(mail)); break;
      case "archive": go(folderOf("archive")(mail)); break;
      case "junk": go(folderOf("spam")(mail)); break;
    }
  }

  return change;
}

export function runStep({data}: ItemOf<"step">): void {
  const changes = targets().map(getMail).map((mail) => changeFor(mail, data.do));
  if (changes.length > 0) changeMail(changes, "stepDone", data.name);
}

// ---- Senders ----

export async function setVerdict(address: string, verdict: Verdict | ""): Promise<void> {
  const key = address.trim().toLowerCase();
  if (key === "") return;
  try {
    await ask("sender/verdict", {address: key, verdict});
    const verdicts = new Map(getState().verdicts);
    if (verdict === "") verdicts.delete(key);
    else verdicts.set(key, verdict);
    setVerdicts(verdicts);
  } catch (error) {
    showFailure(error);
  }
}

const senders = () => [...new Set(targets().map((id) => getMail(id).address).filter(Boolean))];

export async function blockSenders(): Promise<void> {
  const addresses = senders();
  if (addresses.length === 0) return;
  for (const address of addresses) await setVerdict(address, "blocked");
  moveSelected("spam");
}

export async function trustSenders(): Promise<void> {
  for (const address of senders()) {
    await setVerdict(address, "safe");
    await allowImages(address);
  }
  showToast("nowSafe");
}

// ---- Conversations ----

export async function ignoreThread(): Promise<void> {
  const threads = [...new Set(targets().map((id) => getMail(id).thread))];
  if (threads.length === 0) return;
  const {ignored} = getState();
  const on = !threads.every((thread) => ignored.has(thread));
  try {
    for (const thread of threads) await ask("thread/ignore", {thread, on});
  } catch (error) {
    return showFailure(error);
  }
  const next = new Set(ignored);
  for (const thread of threads) if (on) next.add(thread); else next.delete(thread);
  setIgnored(next);
  if (!on) return showToast("ignoreOff");

  const inbox = folderOf("inbox");
  const trash = folderOf("trash");
  const mails = targets().flatMap((id) => mailbox.conversation(id)).map(getMail).filter((mail) => mail.folder === inbox(mail) && trash(mail));
  if (mails.length > 0) changeMail([...new Set(mails)].map((mail) => ({id: mail.id, folder: trash(mail)!})), "ignoreOn");
  else showToast("ignoreOn");
}

const essence = (text: string) => text.replace(/^[>\s]+/gm, "").replace(/\s+/g, " ").trim().toLowerCase();

// Throws away mail that a later one in the same conversation quotes in full.
// What you marked, did not read or that has attachments always stays.
export async function cleanThread(): Promise<void> {
  const trash = folderOf("trash");
  const redundant: MailChange[] = [];
  try {
    const seen = new Set<number>();
    for (const target of targets()) {
      const {thread} = getMail(target);
      if (seen.has(thread)) continue;
      seen.add(thread);
      const mails = mailbox.conversation(target).map(getMail).filter((mail) => mail.folder !== trash(mail)).sort((a, b) => a.date - b.date);
      const texts = await Promise.all(mails.map(async (mail) => essence((await ask("mail/body", {id: mail.id})).text)));
      mails.forEach((mail, at) => {
        const goal = trash(mail);
        if (!goal || texts[at] === "" || mail.unread || mail.flagged || mail.pinned || mail.attachments || mail.labels) return;
        if (texts.slice(at + 1).some((later) => later.includes(texts[at]))) redundant.push({id: mail.id, folder: goal});
      });
    }
  } catch (error) {
    return showFailure(error);
  }
  if (redundant.length > 0) changeMail(redundant, "threadCleaned", String(redundant.length));
  else showToast("threadClean");
}

// ---- Snooze ----

const HOUR = 3_600_000;
const MORNING = 8;

// The next time it is this hour, on this day of the week if given.
function nextAt(hour: number, weekday?: number): number {
  const day = new Date(startOfDay(Date.now()));
  do day.setDate(day.getDate() + 1); while (weekday !== undefined && day.getDay() !== weekday);
  day.setHours(hour);

  return day.getTime();
}

export function snoozeTimes(): [text: TextKey, time: number][] {
  const evening = new Date();
  evening.setHours(18, 0, 0, 0);

  return [
    ["inThreeHours", Date.now() + 3 * HOUR],
    ...(evening.getTime() > Date.now() + HOUR ? [["thisEvening", evening.getTime()] as [TextKey, number]] : []),
    ["tomorrowMorning", nextAt(MORNING)], ["thisWeekend", nextAt(MORNING, 6)], ["nextWeek", nextAt(MORNING, 1)],
  ];
}

// "2026-12-31 09:30", also without the time; null when it is not a time ahead.
export function parseTime(text: string): number | null {
  const parts = /^(\d{4})-(\d{1,2})-(\d{1,2})(?:[ T]+(\d{1,2}):(\d{2}))?$/.exec(text.trim());
  if (!parts) return null;
  const [year, month, day, hour = MORNING, minute = 0] = parts.slice(1).map((part) => (part === undefined ? undefined : Number(part)));
  const time = new Date(year!, month! - 1, day, hour, minute).getTime();

  return time > Date.now() ? time : null;
}

// 0 brings it back now.
export function snooze(until: number): void {
  const ids = targets();
  if (ids.length === 0) return;
  if (until > 0) changeMail(ids.map((id) => ({id, snoozed: until})), "snoozedNow");
  else changeMail(ids.map((id) => ({id, snoozed: -Date.now()})), "awake");
}

// ---- The big broom ----

export type Broom = {days: number; keepUnread: boolean};

// What the Fuck it button would archive: old mail in the inboxes, never what you flagged or pinned.
export function sweepable({days, keepUnread}: Broom): Mail[] {
  const before = Date.now() - days * 24 * HOUR;
  const inbox = folderOf("inbox");
  const archive = folderOf("archive");

  return mailbox.allMails().map(getMail).filter((mail) =>
    mail.folder === inbox(mail) && archive(mail) && mail.date < before && !mail.flagged && !mail.pinned && mail.snoozed <= 0 && !(keepUnread && mail.unread));
}

export function sweep(broom: Broom): void {
  const archive = folderOf("archive");
  const mails = sweepable(broom);
  if (mails.length > 0) changeMail(mails.map((mail) => ({id: mail.id, folder: archive(mail)!})), "swept", String(mails.length));
}
