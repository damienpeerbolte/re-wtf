import {ink} from "../colors";
import {useRef, useState} from "react";
import {getNodeRect, type CrElement, type CrPointerEvent} from "@getcreact/creact";
import {addDays, clockText, daysBetween, monthOf, shiftDays, weekNumber, weekOf} from "../dates";
import {holiday, type Country} from "../holidays";
import {language, type Lang} from "../i18n";
import type {PlannerEvent} from "../types";
import {useText} from "../useText";

type Props = {
  month: number;
  weekStart: 0 | 1;
  weekNumbers: boolean;
  country: Country | "";
  lang: Lang;
  events: readonly PlannerEvent[];
  colorOf: (event: PlannerEvent) => string | undefined;
  movable: (event: PlannerEvent) => boolean;
  onOpen: (event: PlannerEvent) => void;
  onDay: (day: number) => void;
  onMenu: (at: CrPointerEvent, event: PlannerEvent | null, day: number) => void;
  onCreate: (day: number) => void;
  onMove: (event: PlannerEvent, start: number, end: number, copy: boolean) => void;
};

const WEEKS = 6;
const SHOWN = 3;
const MOVED = 5;

export default function MonthGrid({month, weekStart, weekNumbers, country, lang, events, colorOf, movable, onOpen, onDay, onMenu, onCreate, onMove}: Props) {
  const t = useText();
  const grid = useRef<CrElement>(null);
  const pressed = useRef<PlannerEvent | null>(null);
  const start = useRef<{x: number; y: number; day: number} | null>(null);
  const [drag, setDrag] = useState<{event: PlannerEvent; day: number; copy: boolean} | null>(null);
  const first = weekOf(month, weekStart);
  const today = addDays(Date.now(), 0);
  const names = language(lang).days;

  const dayAt = (event: CrPointerEvent) => {
    const rect = getNodeRect(grid.current!)!;
    const column = Math.min(6, Math.max(0, Math.floor(((event.clientX - rect.x) / rect.w) * 7)));
    const row = Math.min(WEEKS - 1, Math.max(0, Math.floor(((event.clientY - rect.y) / rect.h) * WEEKS)));

    return addDays(first, row * 7 + column);
  };
  const onPointerDown = (event: CrPointerEvent) => {
    if (event.button !== 0) {
      pressed.current = null;
      return;
    }
    start.current = {x: event.clientX, y: event.clientY, day: dayAt(event)};
    if (pressed.current) event.currentTarget.setPointerCapture(event.pointerId);
  };
  const onPointerMove = (event: CrPointerEvent) => {
    const from = start.current;
    const held = pressed.current;
    if (!from || !held || !movable(held)) return;
    if (!drag && Math.abs(event.clientX - from.x) + Math.abs(event.clientY - from.y) < MOVED) return;
    setDrag({event: held, day: dayAt(event), copy: event.ctrlKey});
  };
  const onPointerUp = () => {
    const held = pressed.current;
    const from = start.current;
    pressed.current = null;
    start.current = null;
    setDrag(null);
    if (!held || !from) return;
    if (!drag) return onOpen(held);
    const step = daysBetween(from.day, drag.day);
    if (step !== 0) onMove(held, shiftDays(held.start, step), shiftDays(held.end, step), drag.copy);
  };
  const cancel = () => {
    pressed.current = null;
    start.current = null;
    setDrag(null);
  };

  return (
    <div className="cal-month">
      <div className="cal-week-names">
        {weekNumbers && <div className="cal-week-number" />}
        {Array.from({length: 7}, (_, index) => <span key={index} className="cal-week-name">{names[(index + weekStart) % 7]}</span>)}
      </div>
      <div className="cal-month-body">
        {weekNumbers && (
          <div className="cal-week-numbers">
            {Array.from({length: WEEKS}, (_, row) => <span key={row} className="cal-week-number">{weekNumber(addDays(first, row * 7 + (weekStart === 0 ? 1 : 0)))}</span>)}
          </div>
        )}
        <div className="cal-weeks" ref={grid} onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp} onPointerCancel={cancel}>
          {Array.from({length: WEEKS}, (_, row) => (
            <div key={row} className="cal-week">
              {Array.from({length: 7}, (_, column) => {
                const day = addDays(first, row * 7 + column);
                const here = events.filter((event) => event.start < addDays(day, 1) && (event.end > day || event.start >= day));
                const feast = holiday(day, country);

                return (
                  <div key={day} className={`cal-cell${monthOf(day) === month ? "" : " cal-outside"}${drag?.day === day ? " cal-target" : ""}`} onContextMenu={(at) => onMenu(at, null, day)}>
                    <div className="cal-cell-head">
                      <button className={`cal-date${day === today ? " cal-date-today" : ""}`} onClick={() => onDay(day)}><span>{new Date(day).getDate()}</span></button>
                      <span className="cal-holiday">{feast}</span>
                      <button className="cal-plus" onClick={() => onCreate(day)}><span>+</span></button>
                    </div>
                    {here.slice(0, here.length > SHOWN ? SHOWN - 1 : SHOWN).map((event) => (
                      <div
                        key={`${event.id}-${event.start}`}
                        className={`cal-chip${event.cancelled ? " cal-cancelled" : ""}`}
                        style={{backgroundColor: colorOf(event), color: ink(colorOf(event))}}
                        onContextMenu={(at) => onMenu(at, event, day)}
                        onPointerDown={() => {
                          pressed.current = event;
                        }}
                      >
                        <span className="cal-text">{`${event.allDay || event.start < day ? "" : `${clockText(event.start)} `}${event.title || t("noTitle")}`}</span>
                      </div>
                    ))}
                    {here.length > SHOWN && <button className="cal-more" onClick={() => onDay(day)}><span>{`+${here.length - SHOWN + 1}`}</span></button>}
                  </div>
                );
              })}
            </div>
          ))}
        </div>
      </div>
    </div>
  );
}
