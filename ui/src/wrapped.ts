import {DAY, HOUR} from "./dates";
import {allMails, getMail} from "./mailbox";
import {getState} from "./store";
import type {Mail} from "./types";

export type Top = {name: string; count: number};
export type Reply = {ms: number; name: string; subject: string; mail: number};
export type Wrapped = {
  received: number; sent: number; bulk: number; attachments: number;
  from: Top[]; to: Top[];
  slowest: Reply | null; fastest: Reply | null;
  monday: {day: number; count: number} | null; // the one with the most mail
  hours: number[]; // received, by hour of the day
  busiest: number;
  night: number; // sent between midnight and five
  weekend: number; // sent
  longest: {subject: string; count: number; mail: number} | null;
  months: number[];
};

const MIN_REPLY = 60_000; // faster is an automatic answer

export function yearsWithMail(): number[] {
  const mails = allMails(); // newest first
  if (mails.length === 0) return [];
  const [newest, oldest] = [mails[0]!, mails[mails.length - 1]!].map((id) => new Date(getMail(id).date).getFullYear()) as [number, number];
  const now = new Date().getFullYear();

  // A mail with a wrong date must not give a list of a thousand years.
  return Array.from({length: Math.max(1, Math.min(newest, now) - Math.max(oldest, now - 30) + 1)}, (_, at) => Math.min(newest, now) - at);
}

const top = (counts: Map<string, Top>): Top[] => [...counts.values()].sort((a, b) => b.count - a.count).slice(0, 5);

function count(counts: Map<string, Top>, key: string, name: string): void {
  const known = counts.get(key);
  if (known) known.count++;
  else counts.set(key, {name, count: 1});
}

export function wrap(year: number): Wrapped {
  const {folders, accounts} = getState();
  const skipped = new Set(folders.filter(({kind}) => kind === "drafts" || kind === "spam" || kind === "trash").map(({id}) => id));
  const sentFolders = new Set(folders.filter(({kind}) => kind === "sent").map(({id}) => id));
  const own = new Set(accounts.flatMap(({config}) => [config.address, ...(config.aliases ?? []).map(({address}) => address)]).map((address) => address.toLowerCase()));
  const [start, end] = [new Date(year, 0, 1).getTime(), new Date(year + 1, 0, 1).getTime()];

  const result: Wrapped = {
    received: 0, sent: 0, bulk: 0, attachments: 0, from: [], to: [], slowest: null, fastest: null, monday: null,
    hours: Array<number>(24).fill(0), busiest: 0, night: 0, weekend: 0, longest: null, months: Array<number>(12).fill(0),
  };
  const [from, to] = [new Map<string, Top>(), new Map<string, Top>()];
  const mondays = new Map<number, number>();
  const threads = new Map<number, {mail: Mail; mine: boolean}[]>();
  const seen = new Set<string>(); // the same mail can be in more folders, at Gmail for one

  for (const id of allMails()) {
    const mail = getMail(id);
    if (mail.date < start || mail.date >= end || skipped.has(mail.folder)) continue;
    const key = `${mail.account}|${mail.date}|${mail.address}|${mail.subject}`;
    if (seen.has(key)) continue;
    seen.add(key);
    const date = new Date(mail.date);
    const mine = sentFolders.has(mail.folder) || own.has(mail.address.toLowerCase());
    if (mine) {
      result.sent++;
      if (date.getHours() < 5) result.night++;
      if (date.getDay() % 6 === 0) result.weekend++;
      for (const name of new Set(mail.to.split(", ").filter(Boolean))) count(to, name.toLowerCase(), name);
    } else {
      result.received++;
      result.months[date.getMonth()]!++;
      result.hours[date.getHours()]!++;
      if (mail.bulk) result.bulk++;
      else if (mail.address) count(from, mail.address.toLowerCase(), mail.from || mail.address);
      if (mail.attachments) result.attachments++;
      if (date.getDay() === 1) {
        const day = new Date(year, date.getMonth(), date.getDate()).getTime();
        mondays.set(day, (mondays.get(day) ?? 0) + 1);
      }
    }
    if (!mail.bulk && mail.thread) {
      const thread = threads.get(mail.thread);
      if (thread) thread.push({mail, mine});
      else threads.set(mail.thread, [{mail, mine}]);
    }
  }

  for (const thread of threads.values()) {
    if (thread.length < 2) continue;
    if (!result.longest || thread.length > result.longest.count) result.longest = {subject: thread[0]!.mail.subject, count: thread.length, mail: thread[0]!.mail.id};
    let waiting: Mail | null = null; // the first mail that has no answer yet
    for (const {mail, mine} of [...thread].sort((a, b) => a.mail.date - b.mail.date)) {
      if (!mine) waiting ??= mail;
      else if (waiting) {
        const ms = mail.date - waiting.date;
        const reply = {ms, name: waiting.from || waiting.address, subject: waiting.subject, mail: mail.id};
        waiting = null;
        if (ms < MIN_REPLY) continue;
        if (!result.slowest || ms > result.slowest.ms) result.slowest = reply;
        if (!result.fastest || ms < result.fastest.ms) result.fastest = reply;
      }
    }
  }
  for (const [day, amount] of mondays) if (!result.monday || amount > result.monday.count) result.monday = {day, count: amount};
  result.busiest = result.hours.indexOf(Math.max(...result.hours));
  result.from = top(from);
  result.to = top(to);

  return result;
}

// "3 days", "5 hours" or "12 minutes"
export function lasted(ms: number): [number, "wrapDays" | "wrapHours" | "wrapMinutes"] {
  if (ms >= 2 * DAY) return [Math.round(ms / DAY), "wrapDays"];

  return ms >= 2 * HOUR ? [Math.round(ms / HOUR), "wrapHours"] : [Math.max(1, Math.round(ms / 60_000)), "wrapMinutes"];
}
