// Days and times of the calendar. A day is the time of its midnight here.
const two = (value: number) => String(value).padStart(2, "0");

export const MINUTE = 60_000;
export const HOUR = 60 * MINUTE;
export const DAY = 24 * HOUR;

export function addDays(time: number, days: number): number {
  const date = new Date(time);

  return new Date(date.getFullYear(), date.getMonth(), date.getDate() + days).getTime();
}

// The same clock time on another day, also when the clock changes in between.
export function shiftDays(time: number, days: number): number {
  const date = new Date(time);
  date.setDate(date.getDate() + days);

  return date.getTime();
}

export function atMinute(day: number, minutes: number): number {
  const date = new Date(day);

  return new Date(date.getFullYear(), date.getMonth(), date.getDate(), 0, minutes).getTime();
}

export const minuteOf = (time: number) => new Date(time).getHours() * 60 + new Date(time).getMinutes();
export const daysBetween = (from: number, to: number) => Math.round((addDays(to, 0) - addDays(from, 0)) / (24 * HOUR));
export const weekOf = (time: number, start: 0 | 1) => addDays(time, -((new Date(time).getDay() - start + 7) % 7));
export const monthOf = (time: number) => new Date(new Date(time).getFullYear(), new Date(time).getMonth(), 1).getTime();
export const addMonths = (time: number, months: number) => new Date(new Date(time).getFullYear(), new Date(time).getMonth() + months, 1).getTime();

// ISO: week 1 is the week with the first Thursday of the year.
export function weekNumber(time: number): number {
  const thursday = addDays(weekOf(time, 1), 3);

  return 1 + Math.floor(daysBetween(new Date(new Date(thursday).getFullYear(), 0, 1).getTime(), thursday) / 7);
}

export const dateText = (time: number) => `${new Date(time).getFullYear()}-${two(new Date(time).getMonth() + 1)}-${two(new Date(time).getDate())}`;
export const clockText = (time: number) => `${two(new Date(time).getHours())}:${two(new Date(time).getMinutes())}`;

export function parseDate(text: string): number | null {
  const parts = /^(\d{4})-(\d{1,2})-(\d{1,2})$/.exec(text.trim());
  if (!parts) return null;
  const [year, month, day] = parts.slice(1).map(Number) as [number, number, number];
  const date = new Date(year, month - 1, day);

  return date.getMonth() === month - 1 && date.getDate() === day ? date.getTime() : null;
}

// Minutes since midnight of "9:30", "9.30", "930" or "9".
export function parseClock(text: string): number | null {
  const parts = /^(\d{1,2})(?:[:.]?(\d{2}))?$/.exec(text.trim());
  if (!parts) return null;
  const minutes = Number(parts[1]) * 60 + Number(parts[2] ?? 0);

  return Number(parts[2] ?? 0) < 60 && minutes < 24 * 60 ? minutes : null;
}

export function isZone(zone: string): boolean {
  try {
    new Intl.DateTimeFormat("en", {timeZone: zone});
    return true;
  } catch {
    return false;
  }
}
