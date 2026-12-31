// Who gets a mail that goes to everyone separately, and what is filled in for them.
import {isAddress, type Person} from "./compose";
import type {Address} from "./types";

export type Sheet = {name: string; people: Person[]; fields: string[]; skipped: number};

const person = ({name, address}: Address, more: Record<string, string> = {}): Person => {
  const full = name.trim() || address.slice(0, address.indexOf("@"));

  return {address: {name: name.trim(), address}, values: {name: full, first: full.includes(",") ? full.split(",")[1].trim() : full.split(/\s+/)[0], email: address, ...more}};
};

export const everyone = (people: readonly Address[]): Person[] => {
  const seen = new Set<string>();

  return people.filter(({address}) => isAddress(address) && !seen.has(address.toLowerCase()) && seen.add(address.toLowerCase())).map((one) => person(one));
};

export function parseCsv(text: string): string[][] {
  const head = text.slice(0, text.search(/\r|\n|$/));
  const mark = [";", "\t", ","].reduce((best, one) => (head.split(one).length > head.split(best).length ? one : best), ",");
  const rows: string[][] = [];
  let row: string[] = [];
  let cell = "";
  let quoted = false;
  const endRow = () => {
    row.push(cell);
    if (row.some((value) => value.trim() !== "")) rows.push(row);
    row = [];
    cell = "";
  };
  for (let at = text.charCodeAt(0) === 0xfeff ? 1 : 0; at < text.length; at++) {
    const char = text[at];
    if (quoted) {
      if (char !== '"') cell += char;
      else if (text[at + 1] === '"') cell += text[++at];
      else quoted = false;
    } else if (char === '"' && cell === "") quoted = true;
    else if (char === mark) {
      row.push(cell);
      cell = "";
    } else if (char === "\n") endRow();
    else if (char !== "\r") cell += char;
  }
  endRow();

  return rows;
}

// The first line has the names of the columns. Null when no column holds addresses.
export function readSheet(name: string, text: string): Sheet | null {
  const [head = [], ...rows] = parseCsv(text);
  const fields = head.map((field) => field.trim().toLowerCase());
  const mail = fields.findIndex((_, at) => rows.some((row) => isAddress((row[at] ?? "").trim())));
  if (mail < 0) return null;
  const named = fields.findIndex((field) => /^(name|full name|naam|volledige naam)$/.test(field));
  const seen = new Set<string>();
  const people: Person[] = [];
  for (const row of rows) {
    const address = (row[mail] ?? "").trim();
    if (!isAddress(address) || seen.has(address.toLowerCase())) continue;
    seen.add(address.toLowerCase());
    const values = Object.fromEntries(fields.map((field, at) => [field, (row[at] ?? "").trim()]).filter(([field]) => field));
    people.push(person({name: named < 0 ? "" : row[named] ?? "", address}, values));
  }

  return {name, people, fields: Object.keys(people[0].values), skipped: rows.length - people.length};
}
