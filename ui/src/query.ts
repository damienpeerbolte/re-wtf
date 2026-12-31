// The search language: plain words go to the host, the rest is tested here, so results stay up to date.
//   from:ada to:me subject:invoice in:sent label:work is:unread|read|flagged|pinned|snoozed
//   has:attachment before:2026-12-01 after:2026-11-01 newer:7 older:30, and - in front turns a word around.
import {ask} from "./host";
import {labelsOf} from "./mailbox";
import {getState} from "./store";
import type {Mail} from "./types";

type Test = (mail: Mail) => boolean;
const DAY = 86_400_000;
const NEVER: Test = () => false;

const IS: Record<string, Test> = {
  unread: (mail) => mail.unread,
  read: (mail) => !mail.unread,
  flagged: (mail) => mail.flagged,
  pinned: (mail) => mail.pinned,
  mentioned: (mail) => mail.mentioned,
  snoozed: (mail) => mail.snoozed > 0,
  bulk: (mail) => mail.bulk,
};

function dateOf(value: string): number {
  const [year, month = 1, day = 1] = value.split("-").map(Number);

  return year > 1900 ? new Date(year, month - 1, day).getTime() : NaN;
}

function dateTest(value: string, passes: (mail: number, at: number) => boolean): Test {
  const at = dateOf(value);

  return Number.isNaN(at) ? NEVER : (mail) => passes(mail.date, at);
}

const has = (text: string, value: string) => text.toLowerCase().includes(value);

const KEYS: Record<string, (value: string) => Test> = {
  from: (value) => (mail) => has(mail.from, value) || has(mail.address, value),
  to: (value) => (mail) => (value === "me" ? mail.toMe : has(mail.to, value)),
  subject: (value) => (mail) => has(mail.subject, value),
  is: (value) => IS[value] ?? NEVER,
  has: (value) => (value === "attachment" ? (mail) => mail.attachments : NEVER),
  before: (value) => dateTest(value, (date, at) => date < at),
  after: (value) => dateTest(value, (date, at) => date >= at),
  newer: (value) => (mail) => mail.date >= Date.now() - Number(value) * DAY,
  older: (value) => (mail) => mail.date < Date.now() - Number(value) * DAY,
  in: (value) => {
    const {folders} = getState();
    const ids = new Set(folders.filter(({kind, name}) => kind === value || name.toLowerCase() === value).map(({id}) => id));

    return (mail) => ids.has(mail.folder);
  },
  account: (value) => {
    const ids = new Set(getState().accounts.filter(({config}) => has(config.address, value)).map(({id}) => id));

    return (mail) => ids.has(mail.account);
  },
  label: (value) => {
    const keywords = new Set(getState().categories.filter(({name}) => name.toLowerCase() === value).map(({keyword}) => keyword));

    return (mail) => labelsOf(mail).some((label) => keywords.has(label));
  },
};

export type Query = {words: string; test: Test};

export function parseQuery(text: string): Query {
  const tests: Test[] = [];
  const words: string[] = [];
  for (const [part, minus, key, quoted, plain] of text.matchAll(/(-?)([a-z]+):(?:"([^"]*)"|(\S+))|"[^"]*"|\S+/gi)) {
    const make = key && KEYS[key.toLowerCase()];
    if (!make) {
      words.push(part);
      continue;
    }
    const test = make((quoted ?? plain).toLowerCase());
    tests.push(minus ? (mail) => !test(mail) : test);
  }

  return {words: words.join(" "), test: (mail) => tests.every((test) => test(mail))};
}

// The test for a whole search; only the words need the host.
export async function searchTest(text: string): Promise<Test> {
  const {words, test} = parseQuery(text);
  if (words === "") return test;
  const ids = new Set(await ask("mails/search", {text: words}));

  return (mail) => ids.has(mail.id) && test(mail);
}
