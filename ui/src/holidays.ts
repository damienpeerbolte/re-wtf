// Public holidays, worked out here so nothing has to be fetched.
import {addDays} from "./dates";

export type Country = "NL" | "BE" | "DE" | "FR" | "GB" | "US";
export const COUNTRIES: readonly Country[] = ["NL", "BE", "DE", "FR", "GB", "US"];

// Easter Sunday (Gauss, Gregorian calendar).
function easter(year: number): number {
  const a = year % 19;
  const b = Math.floor(year / 100);
  const c = year % 100;
  const h = (19 * a + b - Math.floor(b / 4) - Math.floor((b - Math.floor((b + 8) / 25) + 1) / 3) + 15) % 30;
  const l = (32 + 2 * (b % 4) + 2 * Math.floor(c / 4) - h - (c % 4)) % 7;
  const m = Math.floor((a + 11 * h + 22 * l) / 451);
  const sum = h + l - 7 * m + 114;

  return new Date(year, Math.floor(sum / 31) - 1, (sum % 31) + 1).getTime();
}

// The nth weekday of a month; -1 for the last one.
function nth(year: number, month: number, weekday: number, count: number): number {
  if (count < 0) {
    const last = new Date(year, month + 1, 0);
    return new Date(year, month + 1, -((last.getDay() - weekday + 7) % 7)).getTime();
  }
  const first = new Date(year, month, 1).getDay();

  return new Date(year, month, 1 + ((weekday - first + 7) % 7) + (count - 1) * 7).getTime();
}

function of(country: Country, year: number): [time: number, name: string][] {
  const on = (month: number, day: number) => new Date(year, month - 1, day).getTime();
  const sunday = easter(year);
  const after = (days: number) => addDays(sunday, days);
  // A British or American holiday in the weekend moves to a working day.
  const british = (time: number, second = false): number => {
    const day = new Date(time).getDay();
    if (second) return day === 6 || day === 0 ? addDays(time, 2) : day === 1 ? addDays(time, 1) : time;
    return day === 6 ? addDays(time, 2) : day === 0 ? addDays(time, 1) : time;
  };
  switch (country) {
    case "NL": {
      const king = on(4, 27);
      return [
        [on(1, 1), "Nieuwjaarsdag"], [after(-2), "Goede Vrijdag"], [sunday, "Eerste paasdag"], [after(1), "Tweede paasdag"],
        [new Date(king).getDay() === 0 ? addDays(king, -1) : king, "Koningsdag"], [on(5, 5), "Bevrijdingsdag"], [after(39), "Hemelvaartsdag"],
        [after(49), "Eerste pinksterdag"], [after(50), "Tweede pinksterdag"], [on(12, 25), "Eerste kerstdag"], [on(12, 26), "Tweede kerstdag"],
      ];
    }
    case "BE": return [
      [on(1, 1), "Nieuwjaar"], [after(1), "Paasmaandag"], [on(5, 1), "Dag van de Arbeid"], [after(39), "O.L.H. Hemelvaart"], [after(50), "Pinkstermaandag"],
      [on(7, 21), "Nationale feestdag"], [on(8, 15), "O.L.V. Hemelvaart"], [on(11, 1), "Allerheiligen"], [on(11, 11), "Wapenstilstand"], [on(12, 25), "Kerstmis"],
    ];
    case "DE": return [
      [on(1, 1), "Neujahr"], [after(-2), "Karfreitag"], [after(1), "Ostermontag"], [on(5, 1), "Tag der Arbeit"], [after(39), "Christi Himmelfahrt"],
      [after(50), "Pfingstmontag"], [on(10, 3), "Tag der Deutschen Einheit"], [on(12, 25), "1. Weihnachtstag"], [on(12, 26), "2. Weihnachtstag"],
    ];
    case "FR": return [
      [on(1, 1), "Jour de l'an"], [after(1), "Lundi de P\u00e2ques"], [on(5, 1), "F\u00eate du Travail"], [on(5, 8), "Victoire 1945"], [after(39), "Ascension"],
      [after(50), "Lundi de Pentec\u00f4te"], [on(7, 14), "F\u00eate nationale"], [on(8, 15), "Assomption"], [on(11, 1), "Toussaint"], [on(11, 11), "Armistice 1918"], [on(12, 25), "No\u00ebl"],
    ];
    case "GB": return [
      [british(on(1, 1)), "New Year's Day"], [after(-2), "Good Friday"], [after(1), "Easter Monday"], [nth(year, 4, 1, 1), "Early May bank holiday"],
      [nth(year, 4, 1, -1), "Spring bank holiday"], [nth(year, 7, 1, -1), "Summer bank holiday"], [british(on(12, 25)), "Christmas Day"], [british(on(12, 26), true), "Boxing Day"],
    ];
    case "US": return [
      [on(1, 1), "New Year's Day"], [nth(year, 0, 1, 3), "Martin Luther King Jr. Day"], [nth(year, 1, 1, 3), "Presidents' Day"], [nth(year, 4, 1, -1), "Memorial Day"],
      [on(6, 19), "Juneteenth"], [on(7, 4), "Independence Day"], [nth(year, 8, 1, 1), "Labor Day"], [nth(year, 9, 1, 2), "Columbus Day"],
      [on(11, 11), "Veterans Day"], [nth(year, 10, 4, 4), "Thanksgiving"], [on(12, 25), "Christmas Day"],
    ];
  }
}

const known = new Map<string, Map<number, string>>();

export function holiday(day: number, country: Country | ""): string {
  if (country === "") return "";
  const year = new Date(day).getFullYear();
  const key = country + year;
  if (!known.has(key)) known.set(key, new Map(of(country, year)));

  return known.get(key)!.get(day) ?? "";
}
