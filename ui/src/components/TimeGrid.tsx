import {ink} from "../colors";
import {useEffect, useRef, useState, type CSSProperties} from "react";
import {getNodeRect, scrollTo, type CrElement, type CrPointerEvent} from "@getcreact/creact";
import {addDays, atMinute, clockText, HOUR, minuteOf} from "../dates";
import type {PlannerEvent} from "../types";
import {useText} from "../useText";

export type Column = {key: string; day: number; title: string; note?: string; collection?: number};
type Drag = {mode: "new" | "move" | "end"; event: PlannerEvent | null; grab: number; start: number; end: number; column: number; moved: boolean; copy: boolean};
type Props = {
  columns: readonly Column[];
  events: readonly PlannerEvent[];
  workHours: readonly [number, number];
  secondZone: string;
  colorOf: (event: PlannerEvent) => string | undefined;
  movable: (event: PlannerEvent) => boolean;
  onOpen: (event: PlannerEvent) => void;
  onCreate: (start: number, end: number, collection?: number) => void;
  onMove: (event: PlannerEvent, start: number, end: number, copy: boolean) => void;
  onDay: (day: number) => void;
  onMenu: (at: CrPointerEvent, event: PlannerEvent | null, start: number, collection?: number) => void;
  onWholeDay: (day: number, collection?: number) => void;
};

const HOUR_HEIGHT = 52;
const STEP = 15; // minutes
const MOVED = 5; // pixels before a press is a drag
const DAY = 24 * 60;

// Events that overlap stand next to each other.
function layout(events: readonly PlannerEvent[], day: number) {
  const next = addDays(day, 1);
  const shown = events.map((event) => ({
    event, from: event.start <= day ? 0 : minuteOf(event.start), to: event.end >= next ? DAY : minuteOf(event.end), lane: 0, lanes: 1,
  })).map((one) => ({...one, to: Math.max(one.to, one.from + 20)})).sort((a, b) => a.from - b.from || b.to - a.to);
  let group: typeof shown = [];
  let ends: number[] = [];
  const close = () => {
    for (const one of group) one.lanes = ends.length;
    group = [];
    ends = [];
  };
  for (const one of shown) {
    if (ends.every((end) => end <= one.from)) close();
    const free = ends.findIndex((end) => end <= one.from);
    one.lane = free < 0 ? ends.length : free;
    ends[one.lane] = one.to;
    group.push(one);
  }
  close();

  return shown;
}

const zoneClock = (time: number, zone: string): string => {
  try {
    return new Intl.DateTimeFormat("en-GB", {timeZone: zone, hour: "2-digit", minute: "2-digit"}).format(time);
  } catch {
    return "";
  }
};

const isWhole = (event: PlannerEvent) => event.allDay || event.end - event.start >= 24 * HOUR;
const during = (event: PlannerEvent, day: number) => event.start < addDays(day, 1) && (event.end > day || event.start >= day);

export default function TimeGrid(props: Props) {
  const {columns, events, workHours, secondZone, colorOf, movable, onOpen, onCreate, onMove, onDay, onMenu, onWholeDay} = props;
  const t = useText();
  const scroller = useRef<CrElement>(null);
  const grid = useRef<CrElement>(null);
  const pressed = useRef<{mode: "move" | "end"; event: PlannerEvent} | null>(null);
  const from = useRef<{x: number; y: number} | null>(null);
  const [drag, setDrag] = useState<Drag | null>(null);
  const today = addDays(Date.now(), 0);

  // The grid has no height yet when it first appears, so scrolling waits for its layout.
  useEffect(() => {
    const timer = setTimeout(() => scrollTo(scroller.current, Math.max(0, workHours[0] - 0.5) * HOUR_HEIGHT), 30);

    return () => clearTimeout(timer);
  }, []);

  const at = (event: CrPointerEvent) => {
    const rect = getNodeRect(grid.current!)!;
    const column = Math.min(columns.length - 1, Math.max(0, Math.floor(((event.clientX - rect.x) / rect.w) * columns.length)));
    const minute = Math.min(DAY, Math.max(0, ((event.clientY - rect.y) / HOUR_HEIGHT) * 60));

    return {column, minute};
  };
  const snap = (minute: number) => Math.round(minute / STEP) * STEP;

  const onPointerDown = (event: CrPointerEvent) => {
    if (event.button !== 0) {
      pressed.current = null;
      return;
    }
    event.currentTarget.setPointerCapture(event.pointerId);
    from.current = {x: event.clientX, y: event.clientY};
    const {column, minute} = at(event);
    const hit = pressed.current;
    pressed.current = null;
    if (hit) {
      setDrag({mode: hit.mode, event: hit.event, grab: atMinute(columns[column]!.day, minute) - hit.event.start, start: hit.event.start, end: hit.event.end, column, moved: false, copy: false});
    } else {
      const start = atMinute(columns[column]!.day, Math.floor(minute / 30) * 30);
      setDrag({mode: "new", event: null, grab: start, start, end: start + HOUR / 2, column, moved: false, copy: false});
    }
  };
  const onPointerMove = (event: CrPointerEvent) => {
    if (!drag || !from.current) return;
    if (!drag.moved && Math.abs(event.clientX - from.current.x) + Math.abs(event.clientY - from.current.y) < MOVED) return;
    const {column, minute} = at(event);
    const day = columns[column]!.day;
    if (drag.mode === "new") {
      const time = atMinute(columns[drag.column]!.day, snap(minute));
      setDrag({...drag, moved: true, start: Math.min(drag.grab, time), end: Math.max(drag.grab + STEP * 60_000, time)});
    } else if (drag.event && movable(drag.event)) {
      const length = drag.event.end - drag.event.start;
      if (drag.mode === "end") {
        const time = atMinute(day, snap(minute));
        setDrag({...drag, moved: true, end: Math.max(drag.event.start + STEP * 60_000, time)});
      } else {
        const start = atMinute(day, snap(minute - drag.grab / 60_000));
        setDrag({...drag, moved: true, column, start, end: start + length, copy: event.ctrlKey});
      }
    }
  };
  const onPointerUp = () => {
    if (!drag) return;
    setDrag(null);
    from.current = null;
    if (!drag.event) onCreate(drag.start, drag.moved ? drag.end : drag.start + HOUR, columns[drag.column]!.collection);
    else if (!drag.moved) onOpen(drag.event);
    else if (drag.start !== drag.event.start || drag.end !== drag.event.end) onMove(drag.event, drag.start, drag.end, drag.copy);
  };
  const cancel = () => {
    setDrag(null);
    from.current = null;
  };

  const inColumn = ({day, collection}: Column) => events.filter((event) => during(event, day) && (collection === undefined || event.collection === collection));
  const block = (from: number, to: number): CSSProperties => ({top: (from / 60) * HOUR_HEIGHT, height: Math.max(18, ((to - from) / 60) * HOUR_HEIGHT - 2)});

  return (
    <div className="cal-days">
      <div className="cal-heads">
        <div className={`cal-hours${secondZone ? " cal-hours-two" : ""}`} />
        {columns.map((column) => (
          <div key={column.key} className={`cal-head${column.day === today ? " cal-today" : ""}`}>
            <button className="cal-head-title" onClick={() => onDay(column.day)}><span>{column.title}</span></button>
            {column.note && <span className="cal-holiday">{column.note}</span>}
            {inColumn(column).filter(isWhole).slice(0, 4).map((event) => (
              <button key={`${event.id}-${event.start}`} className="cal-whole" style={{backgroundColor: colorOf(event), color: ink(colorOf(event))}} onClick={() => onOpen(event)} onContextMenu={(at) => onMenu(at, event, event.start)}>
                <span className="cal-text">{event.title || t("noTitle")}</span>
              </button>
            ))}
            <button className="cal-add" onClick={() => onWholeDay(column.day, column.collection)}><span>{t("addAllDay")}</span></button>
          </div>
        ))}
      </div>
      <div className="scroller cal-scroller" ref={scroller}>
        <div className="cal-grid" style={{height: 24 * HOUR_HEIGHT}}>
          <div className={`cal-hours${secondZone ? " cal-hours-two" : ""}`}>
            {Array.from({length: 24}, (_, hour) => (
              <div key={hour} className="cal-hour" style={{height: HOUR_HEIGHT}}>
                {secondZone && <span className="cal-hour-second">{zoneClock(atMinute(columns[0]!.day, hour * 60), secondZone)}</span>}
                <span>{`${String(hour).padStart(2, "0")}:00`}</span>
              </div>
            ))}
          </div>
          <div className="cal-columns" ref={grid} onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp} onPointerCancel={cancel}
            onContextMenu={(event) => {
              const {column, minute} = at(event);
              onMenu(event, null, atMinute(columns[column]!.day, Math.floor(minute / 30) * 30), columns[column]!.collection);
            }}>
            {columns.map((column, index) => {
              const {day} = column;
              const weekend = [0, 6].includes(new Date(day).getDay());
              const now = Date.now();

              return (
                <div key={column.key} className="cal-column">
                  {!weekend && <div className="cal-work" style={{top: workHours[0] * HOUR_HEIGHT, height: (workHours[1] - workHours[0]) * HOUR_HEIGHT}} />}
                  {Array.from({length: 24}, (_, hour) => <div key={hour} className="cal-rule" style={{top: hour * HOUR_HEIGHT}} />)}
                  {layout(inColumn(column).filter((event) => !isWhole(event)), day).map(({event, from, to, lane, lanes}) => (
                    <div
                      key={`${event.id}-${event.start}`}
                      className={`cal-event${event.free ? " cal-free" : ""}${event.cancelled ? " cal-cancelled" : ""}${drag?.moved && drag.event === event && !drag.copy ? " cal-dragged" : ""}`}
                      style={{...block(from, to), left: `${(lane / lanes) * 100}%`, width: `${96 / lanes}%`, backgroundColor: colorOf(event), color: ink(colorOf(event))}}
                      onContextMenu={(at) => onMenu(at, event, event.start)}
                      onPointerDown={() => {
                        pressed.current ??= {mode: "move", event};
                      }}
                    >
                      <span className="cal-text">{event.title || t("noTitle")}</span>
                      {to - from >= 40 && <span className="cal-time">{`${clockText(event.start)} - ${clockText(event.end)}${event.place ? `  ${event.place}` : ""}`}</span>}
                      {movable(event) && to < DAY && (
                        <div
                          className="cal-grip"
                          onPointerDown={() => {
                            pressed.current = {mode: "end", event};
                          }}
                        />
                      )}
                    </div>
                  ))}
                  {drag && (drag.moved || drag.mode === "new") && drag.start < addDays(day, 1) && drag.end > day && (columns[drag.column]!.day !== day || drag.column === index) && (
                    <div className="cal-ghost" style={block(drag.start <= day ? 0 : minuteOf(drag.start), drag.end >= addDays(day, 1) ? DAY : minuteOf(drag.end))}>
                      <span className="cal-text">{`${drag.copy ? "+ " : ""}${clockText(drag.start)} - ${clockText(drag.end)}`}</span>
                    </div>
                  )}
                  {day === today && <div className="cal-now" style={{top: (minuteOf(now) / 60) * HOUR_HEIGHT}} />}
                </div>
              );
            })}
          </div>
        </div>
      </div>
    </div>
  );
}
