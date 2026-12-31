// The part of RRULE that the forms can show. Anything else stays as it is.
import {addDays} from "./dates";

export type Every = "DAILY" | "WEEKLY" | "MONTHLY" | "YEARLY";
export type Repeat = {
  every: Every;
  step: number;
  days: number[]; // of the week, 0 is Sunday
  nth: number; // monthly on the nth weekday, -1 for the last; 0: on the same date
  until: number; // the last day, 0: none
  count: number; // 0: no limit
};

const DAYS = ["SU", "MO", "TU", "WE", "TH", "FR", "SA"];
const KNOWN = new Set(["FREQ", "INTERVAL", "BYDAY", "UNTIL", "COUNT", "WKST", "BYMONTHDAY", "BYMONTH", "BYSETPOS"]);

// Null for a rule that says more than the form can hold.
export function parseRepeat(rule: string, start: number): Repeat | null {
  const parts = new Map(rule.replace(/^RRULE:/i, "").toUpperCase().split(";").filter(Boolean).map((part) => part.split("=") as [string, string]));
  const every = parts.get("FREQ") as Every;
  if (!["DAILY", "WEEKLY", "MONTHLY", "YEARLY"].includes(every) || [...parts.keys()].some((key) => !KNOWN.has(key))) return null;
  const date = new Date(start);
  if (parts.has("BYMONTHDAY") && Number(parts.get("BYMONTHDAY")) !== date.getDate()) return null;
  if (parts.has("BYMONTH") && (every !== "YEARLY" || Number(parts.get("BYMONTH")) !== date.getMonth() + 1)) return null;

  let nth = 0;
  let days: number[] = [];
  const by = parts.get("BYDAY")?.split(",") ?? [];
  if (every === "WEEKLY") {
    days = by.map((day) => DAYS.indexOf(day));
    if (days.includes(-1)) return null;
  } else if (every === "MONTHLY" && by.length === 1) {
    const [, count, day] = /^([+-]?\d+)?([A-Z]{2})$/.exec(by[0]!) ?? [];
    nth = Number(count ?? parts.get("BYSETPOS") ?? 0);
    if (nth === 0 || DAYS.indexOf(day ?? "") !== date.getDay()) return null;
  } else if (by.length > 0) {
    return null;
  }
  if (parts.has("BYSETPOS") && nth === 0) return null;

  const last = /^(\d{4})(\d{2})(\d{2})(?:T(\d{2})(\d{2})(\d{2})(Z)?)?$/.exec(parts.get("UNTIL") ?? "");
  let until = 0;
  if (last) {
    const [year, month, day, hour, minute] = last.slice(1, 6).map((part) => Number(part ?? 0)) as [number, number, number, number, number];
    until = addDays(last[7] ? Date.UTC(year, month - 1, day, hour, minute) : new Date(year, month - 1, day).getTime(), 0);
  }

  return {every, step: Number(parts.get("INTERVAL") ?? 1), days, nth, until, count: Number(parts.get("COUNT") ?? 0)};
}

export function buildRepeat({every, step, days, nth, until, count}: Repeat, start: number, allDay: boolean): string {
  const parts = [`FREQ=${every}`];
  if (step > 1) parts.push(`INTERVAL=${step}`);
  if (every === "WEEKLY") {
    const chosen = days.length > 0 ? days : [new Date(start).getDay()];
    parts.push(`BYDAY=${[...chosen].sort((a, b) => ((a + 6) % 7) - ((b + 6) % 7)).map((day) => DAYS[day]).join(",")}`);
  }
  if (every === "MONTHLY" && nth !== 0) parts.push(`BYDAY=${nth}${DAYS[new Date(start).getDay()]}`);
  if (count > 0) {
    parts.push(`COUNT=${count}`);
  } else if (until > 0) {
    // Including the whole last day.
    const text = new Date(addDays(until, 1) - 1000).toISOString().replace(/[-:]|\.\d+/g, "");
    const date = new Date(until);
    parts.push(`UNTIL=${allDay ? `${date.getFullYear()}${String(date.getMonth() + 1).padStart(2, "0")}${String(date.getDate()).padStart(2, "0")}` : text}`);
  }

  return parts.join(";");
}

// Which of its weekday in the month this is: 1 to 4, or -1 for a fifth one.
export const nthOf = (time: number): number => {
  const week = Math.ceil(new Date(time).getDate() / 7);

  return week > 4 ? -1 : week;
};
