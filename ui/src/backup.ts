// Settings in a file, for another computer. Accounts, passwords and rules stay out of it.
import {ask} from "./host";
import {COLORS} from "./colors";
import {isZone} from "./dates";
import {COUNTRIES} from "./holidays";
import {languages, type Lang} from "./i18n";
import {listOf, saveItem} from "./organizer";
import {changeSettings, defaults, getState, setSnippets, showFailure, showToast, type Settings} from "./store";
import {themes} from "./themes";
import type {Color} from "./types";

// These say something about the accounts or the day on this computer.
const LOCAL = ["favorites", "order", "muted", "hidden", "collapsed", "myDay", "recent", "favoritePeople"] as const;

const one = (...allowed: unknown[]) => (value: unknown) => allowed.includes(value);
const size = (value: unknown) => typeof value === "number" && value >= 100 && value <= 2000;
const hours = (value: unknown) =>
  Array.isArray(value) && value.length === 2 && value.every((hour) => Number.isInteger(hour) && hour >= 0 && hour <= 24);

const FITS: Partial<Record<keyof Settings, (value: unknown) => boolean>> = {
  theme: (value) => typeof value === "string" && Object.keys(themes).includes(value),
  lang: (value) => typeof value === "string" && Object.keys(languages).includes(value as Lang),
  effects: one("off", "mid", "full"),
  tone: one("raw", "clean"),
  density: one("compact", "roomy"),
  pane: one("right", "bottom", "off"),
  keys: one("outlook", "gmail", "vim"),
  calendar: one("day", "work", "week", "month", "list"),
  weekStart: one(0, 1),
  holidays: one("", ...COUNTRIES),
  secondZone: (value) => value === "" || (typeof value === "string" && isZone(value)),
  undoSend: one(0, 5, 10, 30),
  defaultAlarm: one(-1, 5, 15, 30, 60, 1440),
  listWidth: size,
  listHeight: size,
  quiet: hours,
  workHours: hours,
};

type Entry = Record<string, unknown>;
const entries = (value: unknown): Entry[] =>
  (Array.isArray(value) ? value : []).filter((entry): entry is Entry => typeof entry === "object" && entry !== null).slice(0, 1000);
const text = (value: unknown): value is string => typeof value === "string";
const color = (value: unknown): Color => (text(value) && value in COLORS ? (value as Color) : "gray");

export async function exportSettings(): Promise<void> {
  const {settings, lists, snippets, categories} = getState();
  const kept = Object.fromEntries(Object.entries(settings).filter(([key]) => !(LOCAL as readonly string[]).includes(key)));
  const file = {
    app: "rewtf", version: 1, settings: kept,
    searches: listOf(lists, "search").map(({data}) => data),
    notes: listOf(lists, "note").map(({data}) => data),
    snippets: snippets.map(({kind, name, subject, html}) => ({kind, name, subject, html})),
    categories: categories.map(({name, color}) => ({name, color})),
  };
  try {
    const {name} = await ask("files/saveText", {name: "rewtf-settings.json", text: JSON.stringify(file, null, 2)});
    if (name) showToast("savedFile", name);
  } catch (error) {
    showFailure(error);
  }
}

// What is here already stays; only what is new is added.
export async function importSettings(): Promise<void> {
  try {
    const file = await ask("files/text", undefined);
    if (!file.name) return;
    let read: Entry;
    try {
      read = JSON.parse(file.text) as Entry;
    } catch {
      return showToast("backupUnknown");
    }
    if (!["rewtf", "mailcreact"].includes(read?.app as string) || read.version !== 1) return showToast("backupUnknown");

    const {lists, snippets, categories} = getState();
    const hasSearch = new Set(listOf(lists, "search").map(({data}) => data.name));
    const hasNote = new Set(listOf(lists, "note").map(({data}) => data.text));
    for (const {name, text: words} of entries(read.searches)) {
      if (text(name) && text(words) && !hasSearch.has(name)) await saveItem("search", {name, text: words});
    }
    for (const note of entries(read.notes)) {
      if (!text(note.text) || hasNote.has(note.text)) continue;
      await saveItem("note", {text: note.text, color: color(note.color), updated: Number(note.updated) || Date.now()});
    }
    for (const {kind, name, subject, html} of entries(read.snippets)) {
      if ((kind !== "signature" && kind !== "template" && kind !== "text") || !text(name) || !text(subject) || !text(html)) continue;
      if (!snippets.some((mine) => mine.kind === kind && mine.name === name)) setSnippets(await ask("snippet/save", {kind, name, subject, html}));
    }
    for (const entry of entries(read.categories)) {
      const {name} = entry;
      if (text(name) && name && !categories.some((mine) => mine.name === name)) await ask("category/save", {name, color: color(entry.color)});
    }
    const given = typeof read.settings === "object" && read.settings !== null ? (read.settings as Entry) : {};
    const good = Object.entries(given).filter(([key, value]) => {
      if (!(key in defaults) || (LOCAL as readonly string[]).includes(key)) return false;
      const fits = FITS[key as keyof Settings];
      return fits ? fits(value) : typeof value === "boolean" && typeof defaults[key as keyof Settings] === "boolean";
    });
    changeSettings(Object.fromEntries(good) as Partial<Settings>);
    showToast("backupRead", file.name);
  } catch (error) {
    showFailure(error);
  }
}
