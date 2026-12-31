// What the calendar, people and tasks screens share: reading and changing items.
import {useEffect, useState} from "react";
import {addDays, atMinute, clockText, dateText, HOUR, minuteOf} from "./dates";
import {ask} from "./host";
import {translator} from "./i18n";
import {getMail, hasMail} from "./mailbox";
import {setPending, getState, showFailure, showToast, useStore, setView} from "./store";
import type {
  Answer, Collection, Contact, ContactFields, EventFields, InviteWords, Mail, MailBody, Part, Planner, PlannerEvent, PlannerItem, Task, TaskFields,
} from "./types";

export const EMPTY: Planner = {collections: [], events: [], tasks: [], contacts: [], statuses: []};
export type Scope = "one" | "all";

let localZone = "";
export let allZones: readonly string[] = [];
export async function loadZones(): Promise<void> {
  if (localZone) return;
  const {zones, local} = await ask("planner/zones", undefined);
  allZones = zones;
  localZone = local;
}

export function usePlanner(from: number, to: number): Planner | null {
  const revision = useStore((state) => state.plannerRevision);
  const [planner, setPlanner] = useState<Planner | null>(null);

  useEffect(() => {
    let stale = false;
    ask("planner/load", {from, to}).then((next) => !stale && setPlanner(next), (error) => !stale && showFailure(error));

    return () => {
      stale = true;
    };
  }, [from, to, revision]);

  return planner;
}

// Linked calendars are only for looking.
export const canChange = (collection: Collection | undefined) => collection !== undefined && collection.service !== "link";
export const ofKind = (collections: readonly Collection[], kind: Part) => collections.filter((one) => one.kind === kind);
// A calendar without a colour of its own gets one that stays the same.
const SPARE = ["#22d3ee", "#a3e635", "#fb7185", "#c084fc", "#fbbf24", "#34d399"];

export const colorOfCollection = (collection?: Collection): string => /^#[0-9a-f]{6}/i.exec(collection?.color ?? "")?.[0] ?? SPARE[(collection?.id ?? 0) % SPARE.length]!;

export function newEvent(start: number, end = start + HOUR, allDay = false): EventFields {
  return {
    title: "", place: "", text: "", start, end, allDay, zone: "", rule: "", alarm: allDay ? -1 : getState().settings.defaultAlarm,
    free: allDay, secret: false, link: "", online: false, people: [],
  };
}

export const newTask = (): TaskFields => ({title: "", text: "", due: 0, done: false, starred: false, rule: ""});
export const newContact = (): ContactFields => ({
  name: "", company: "", emails: [], phones: [], job: "", address: "", birthday: "", note: "", photo: "", groups: [],
});

// The next whole hour on that day.
export function goodStart(day: number): number {
  const now = Date.now();
  const hour = day === addDays(now, 0) ? new Date(now).getHours() + 1 : getState().settings.workHours[0];

  return atMinute(day, Math.min(hour, 23) * 60);
}

export const fieldsOf = (item: PlannerItem): EventFields => ({
  title: item.title, place: item.place, text: item.text, start: item.start, end: item.end, allDay: item.allDay, zone: item.zone, rule: item.rule,
  alarm: item.alarm, free: item.free, secret: item.secret, link: item.link, online: false, people: item.people,
});

export function when({start, end, allDay}: Pick<PlannerEvent, "start" | "end" | "allDay">): string {
  const last = allDay ? addDays(end - 1, 0) : addDays(end, 0);
  if (allDay) return last > start ? `${dateText(start)} - ${dateText(last)}` : dateText(start);

  return last > addDays(start, 0) ? `${dateText(start)} ${clockText(start)} - ${dateText(end)} ${clockText(end)}` : `${dateText(start)} ${clockText(start)} - ${clockText(end)}`;
}

// What guests get to read, in the language of the app.
export function inviteWords(event: Pick<EventFields, "title" | "place" | "text" | "start" | "end" | "allDay" | "link" | "zone">, isNew: boolean): InviteWords {
  const {lang} = getState().settings;
  const t = translator(lang, "clean");
  const zone = event.zone || localZone;
  const title = event.title || t("noTitle");
  const text = [
    title, `${when(event)}${zone && !event.allDay ? ` (${zone})` : ""}`, event.place, event.link, event.text && `\n${event.text}`,
  ].filter(Boolean).join("\n");

  return {subject: `${t(isNew ? "invitation" : "invitationChanged")}: ${title}`, text, cancelled: `${t("invitationCancelled")}: ${title}`};
}

export function answerWords(event: Pick<PlannerEvent, "title">, status: Answer | "counter", comment: string): InviteWords {
  const t = translator(getState().settings.lang, "clean");
  const answer = t(status === "accepted" ? "accepted" : status === "declined" ? "declined" : status === "counter" ? "proposedTime" : "tentative");

  return {subject: `${answer}: ${event.title || t("noTitle")}`, text: comment || answer};
}

export async function moveEvent(event: PlannerEvent, start: number, end: number, scope: Scope, copy: boolean): Promise<void> {
  try {
    const item = await ask("planner/item", {id: event.id, at: event.at});
    const fields = {...fieldsOf(item), start, end};
    if (copy) {
      await ask("planner/save", {collection: event.collection, event: {...fields, rule: "", people: [], link: ""}});
    } else {
      const words = item.people.length > 0 && item.mine ? inviteWords(fields, false) : undefined;
      await ask("planner/save", {collection: event.collection, id: event.id, at: event.at, scope, event: fields, ...(words && {words})});
    }
  } catch (error) {
    showFailure(error);
  }
}

export async function saveTask(collection: number, task: TaskFields, id?: number): Promise<void> {
  const {title, text, due, done, starred, rule} = task;
  await ask("planner/save", {collection, ...(id !== undefined && {id}), task: {title, text, due, done, starred, rule}});
}

export const changeTask = (task: Task, next: Partial<TaskFields>) => saveTask(task.collection, {...task, ...next}, task.id).catch(showFailure);

export async function saveContact(collection: number, contact: ContactFields, id?: number): Promise<void> {
  const {name, company, emails, phones, job, address, birthday, note, photo, groups} = contact;
  await ask("planner/save", {collection, ...(id !== undefined && {id}), contact: {name, company, emails, phones, job, address, birthday, note, photo, groups}});
}

export async function importFile(collection: number): Promise<void> {
  try {
    const {id: count} = await ask("planner/open", {collection});
    if (count > 0) showToast("imported", String(count));
  } catch (error) {
    showFailure(error);
  }
}

export async function exportFile(what: {id?: number; collection?: number; csv?: boolean}): Promise<void> {
  try {
    const {name} = await ask("planner/saveFile", what);
    if (name) showToast("saved", name);
  } catch (error) {
    showFailure(error);
  }
}

// ---- Something from a mail ----

const quote = (mail: Mail, body: MailBody | null) => `${mail.from || mail.address}\n\n${body?.text ?? mail.preview}`.slice(0, 4000);

async function fromMail(id: number, make: (mail: Mail, text: string) => void): Promise<void> {
  if (!hasMail(id)) return;
  const mail = getMail(id);
  const body = await ask("mail/body", {id}).catch(() => null);
  make(mail, quote(mail, body));
}

export const taskFromMail = (id: number) => fromMail(id, (mail, text) => {
  setPending({task: {title: mail.subject, text}});
  setView("tasks");
});
export const eventFromMail = (id: number) => fromMail(id, (mail, text) => {
  const start = goodStart(addDays(Date.now(), 0));
  setPending({event: {title: mail.subject, text, start, end: start + HOUR, people: mail.address ? [{address: mail.address, name: mail.from}] : []}});
  setView("calendar");
});

// ---- People ----

const plainName = (contact: Contact) => contact.name.toLowerCase().replace(/[^\p{L}\p{N}]+/gu, " ").trim();

// Groups of contacts that look like the same person: the same name or a shared address.
export function duplicates(contacts: readonly Contact[]): Contact[][] {
  const group = new Map<Contact, Contact[]>();
  const seen = new Map<string, Contact>();
  for (const contact of contacts) {
    group.set(contact, [contact]);
    for (const key of [plainName(contact), ...contact.emails.map((email) => email.toLowerCase())].filter(Boolean)) {
      const other = seen.get(key);
      if (!other) seen.set(key, contact);
      else if (group.get(other) !== group.get(contact)) {
        const together = [...group.get(other)!, ...group.get(contact)!];
        for (const one of together) group.set(one, together);
      }
    }
  }

  return [...new Set(group.values())].filter((together) => together.length > 1);
}

export async function mergeContacts([first, ...others]: readonly Contact[]): Promise<void> {
  if (!first) return;
  const all = [first, ...others];
  const one = (field: "name" | "company" | "job" | "address" | "birthday" | "photo") => all.map((contact) => contact[field]).find(Boolean) ?? "";
  const together = (field: "emails" | "phones" | "groups") => {
    const kept = new Map<string, string>();
    for (const value of all.flatMap((contact) => contact[field])) {
      const key = field === "phones" ? value.replace(/[^\d+]/g, "") : value.toLowerCase();
      if (!kept.has(key)) kept.set(key, value);
    }
    return [...kept.values()];
  };
  // The merged one is saved before the others go.
  await saveContact(first.collection, {
    name: one("name"), company: one("company"), job: one("job"), address: one("address"), birthday: one("birthday"), photo: one("photo"),
    emails: together("emails"), phones: together("phones"), groups: together("groups"),
    note: [...new Set(all.map((contact) => contact.note.trim()).filter(Boolean))].join("\n\n"),
  }, first.id);
  for (const other of others) await ask("planner/remove", {id: other.id});
}

// ---- When everyone can ----

export function firstFree(busy: readonly (readonly [number, number])[], from: number, length: number, [open, close]: readonly [number, number]): number | null {
  const step = 30 * 60_000;
  const end = addDays(from, 14);
  for (let time = Math.ceil(from / step) * step; time < end; time += step) {
    const weekday = new Date(time).getDay();
    if (weekday === 0 || weekday === 6 || minuteOf(time) < open * 60 || time + length > atMinute(time, close * 60)) continue;
    if (busy.every(([start, stop]) => stop <= time || start >= time + length)) return time;
  }

  return null;
}
