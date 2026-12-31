import {addDays, atMinute, clockText} from "../dates";
import type {Busy} from "../types";
import {useText} from "../useText";
import Button from "./Button";

type Props = {
  busy: readonly Busy[]; start: number; end: number; hours: readonly [number, number];
  onPick: (start: number) => void; // a moment that was clicked
};

const STEP = 30;

// Everybody's day below each other, so a time that suits all is easy to see.
export default function Schedule({busy, start, end, hours: [open, close], onPick}: Props) {
  const t = useText();
  const day = addDays(start, 0);
  const first = Math.max(0, open - 1);
  const last = Math.min(24, close + 1);
  const slots = Array.from({length: ((last - first) * 60) / STEP}, (_, at) => atMinute(day, first * 60 + at * STEP));
  const length = STEP * 60_000;
  const taken = (one: Busy, time: number) => one.times.some(([from, to]) => from < time + length && to > time);

  return (
    <div className="schedule">
      <div className="setting-options">
        <Button onClick={() => onPick(start + (addDays(day, -1) - day))}>{"<"}</Button>
        <Button onClick={() => onPick(start + (addDays(day, 1) - day))}>{">"}</Button>
      </div>
      <div className="schedule-row">
        <span className="schedule-name" />
        {slots.filter((_, at) => at % 2 === 0).map((time) => <span key={time} className="schedule-hour">{clockText(time).slice(0, 2)}</span>)}
      </div>
      {busy.map((one) => (
        <div key={one.address} className="schedule-row">
          <span className="schedule-name">{one.address}</span>
          {slots.map((time) => (
            <button key={time} onClick={() => onPick(time)}
              className={`schedule-slot${!one.known ? " schedule-unknown" : taken(one, time) ? " schedule-busy" : ""}${time < end && time + length > start ? " schedule-chosen" : ""}`} />
          ))}
        </div>
      ))}
      <span className="form-hint">{t("scheduleHint")}</span>
    </div>
  );
}
