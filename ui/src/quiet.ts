// Whether an hour falls in the quiet ones, which may run past midnight.
export const isQuiet = ([from, to]: readonly [number, number], hour: number): boolean =>
  from < to ? hour >= from && hour < to : from > to && (hour >= from || hour < to);
