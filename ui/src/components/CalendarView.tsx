import type {CrPointerEvent} from "@getcreact/creact";
import {useEffect, useMemo, useState} from "react";
import {useEscape} from "../escape";
import {addDays, addMonths, clockText, HOUR, monthOf, weekNumber, weekOf} from "../dates";
import {holiday} from "../holidays";
import {ask} from "../host";
import {dayLabel, errorKey, language, monthLabel} from "../i18n";
import {
  canChange, colorOfCollection, EMPTY, exportFile, fieldsOf, goodStart, importFile, loadZones, moveEvent, newEvent, ofKind, usePlanner,
} from "../planner";
import {openMenu} from "../menu";
import {eventCard} from "../projects";
import {changeSettings, getState, setDialog, setPending, showFailure, useStore, type CalendarMode} from "../store";
import type {Collection, EventFields, PlannerEvent} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import EventForm, {nameOf, type Editing} from "./EventForm";
import Field from "./Field";
import MonthGrid from "./MonthGrid";
import Problems from "./Problems";
import TimeGrid, {type Column} from "./TimeGrid";

const MODES: readonly CalendarMode[] = ["day", "work", "week", "month", "list"];
const LIST_DAYS = 28;
const COLORS = ["#2f7df6", "#23a455", "#f08019", "#9150f0", "#ec4fa8", "#0f9f9a"];

type Asked = {event: PlannerEvent; start: number; end: number; copy: boolean};

export default function CalendarView() {
  const t = useText();
  const settings = useStore((state) => state.settings);
  const accounts = useStore((state) => state.accounts);
  const pending = useStore((state) => state.pending);
  const {calendar: mode, hidden, sideBySide, weekNumbers, weekStart, workHours, holidays, secondZone, lang} = settings;
  const [day, setDay] = useState(addDays(Date.now(), 0));
  const [editing, setEditing] = useState<Editing | null>(null);
  useEscape(editing !== null, () => setEditing(null));
  const [asked, setAsked] = useState<Asked | null>(null);
  const [adding, setAdding] = useState<"calendar" | "link" | null>(null);

  const [from, to] = useMemo((): [number, number] => {
    if (mode === "day") return [day, addDays(day, 1)];
    if (mode === "list") return [day, addDays(day, LIST_DAYS)];
    if (mode === "month") return [weekOf(monthOf(day), weekStart), addDays(weekOf(monthOf(day), weekStart), 42)];
    const first = weekOf(day, mode === "work" ? 1 : weekStart);
    return [first, addDays(first, mode === "work" ? 5 : 7)];
  }, [mode, day, weekStart]);
  const planner = usePlanner(from, to);
  const {collections: all, events} = planner ?? EMPTY;
  const collections = useMemo(() => ofKind(all, "calendar"), [all]);
  const sources = useMemo(() => new Map(collections.map((one) => [one.id, one])), [collections]);
  const shown = useMemo(() => events.filter((event) => !hidden.includes(event.collection)), [events, hidden]);
  const visible = collections.filter((one) => !hidden.includes(one.id));
  const target = visible.find(canChange) ?? collections.find(canChange);

  useEffect(() => void loadZones().catch(showFailure), []);
  useEffect(() => {
    if (!planner || !pending) return;
    const {event, at} = pending;
    if (event && !target) return;
    setPending(null);
    if (at) setDay(addDays(at, 0));
    if (!event || !target) return;
    const start = event.start ?? goodStart(addDays(Date.now(), 0));
    setEditing({collection: target.id, fields: {...newEvent(start), ...event}});
  }, [planner, pending]);

  const create = (fields: EventFields, collection = target?.id) => collection !== undefined && setEditing({collection, fields});
  const open = async (event: PlannerEvent) => {
    try {
      const item = await ask("planner/item", {id: event.id, at: event.at});
      setEditing({id: event.id, at: event.at, collection: event.collection, fields: fieldsOf(item), item});
    } catch (error) {
      showFailure(error);
    }
  };
  // An event with guests is changed in the form, where it says that they hear about it.
  const movable = (event: PlannerEvent) => canChange(sources.get(event.collection)) && event.people.length === 0;
  const move = (event: PlannerEvent, start: number, end: number, copy: boolean) => {
    if (event.repeats && !copy) setAsked({event, start, end, copy});
    else void moveEvent(event, start, end, "all", copy);
  };
  const colorOf = (event: PlannerEvent) => colorOfCollection(sources.get(event.collection));
  const step = (direction: number) => setDay(
    mode === "month" ? addMonths(day, direction) : addDays(day, direction * (mode === "day" ? 1 : mode === "list" ? LIST_DAYS : 7)),
  );
  const openDay = (next: number) => {
    setDay(next);
    changeSettings({calendar: "day"});
  };

  // Guests hear about a change and a series has more than one day: the form asks about those.
  const eventMenu = (at: CrPointerEvent, event: PlannerEvent | null, start: number, collection?: number) => openMenu(at, [
    ...(event ? [
      {text: "open", run: () => void open(event)} as const,
      {text: "saveIcs", run: () => void exportFile({id: event.id})} as const,
      {text: "addToProject", run: () => setDialog({kind: "project", cards: [eventCard(event)]})} as const,
      "line" as const,
    ] : []),
    {text: "newEvent", disabled: !target, run: () => create(newEvent(mode === "month" && !event ? goodStart(start) : start), collection)},
    mode !== "day" && {text: "dayView", run: () => openDay(addDays(start, 0))},
    "line",
    event !== null && movable(event) && !event.repeats && {
      text: "doDelete", hot: true, sure: true, run: () => void ask("planner/remove", {id: event.id}).catch(showFailure),
    },
  ]);

  if (editing) return <EventForm key={`${editing.id}-${editing.at}`} start={editing} collections={collections} onClose={() => setEditing(null)} />;

  const days = Array.from({length: mode === "day" ? 1 : mode === "work" ? 5 : 7}, (_, index) => addDays(from, index));
  const columns: Column[] = mode === "day" && sideBySide && visible.length > 1
    ? visible.map((one) => ({key: String(one.id), day, title: nameOf(one, accounts, t("thisComputer")), collection: one.id}))
    : days.map((one) => ({key: String(one), day: one, title: `${language(lang).days[new Date(one).getDay()]} ${new Date(one).getDate()}`, note: holiday(one, holidays)}));

  return (
    <div className="calendar">
      <div className="cal-main">
        <div className="toolbar cal-toolbar">
          <Button kind="main" disabled={!target} onClick={() => create(newEvent(goodStart(mode === "day" ? day : addDays(Date.now(), 0))))}>{t("newEvent")}</Button>
          <Button onClick={() => step(-1)}>{"<"}</Button>
          <Button active={day === addDays(Date.now(), 0)} onClick={() => setDay(addDays(Date.now(), 0))}>{t("today")}</Button>
          <Button onClick={() => step(1)}>{">"}</Button>
          <span className="cal-title">{`${mode === "day" ? dayLabel(day, lang) : monthLabel(mode === "month" ? day : from, lang)}${weekNumbers && mode !== "month" ? `  ${t("week")} ${weekNumber(from)}` : ""}`}</span>
          <div className="cal-gap" />
          {MODES.map((one) => <Button key={one} active={one === mode} onClick={() => changeSettings({calendar: one})}>{t(`${one}View`)}</Button>)}
        </div>
        {asked && (
          <div className="cal-question">
            <span>{t("whichOnes")}</span>
            {(["one", "all"] as const).map((scope) => (
              <Button key={scope} onClick={() => {
                setAsked(null);
                void moveEvent(asked.event, asked.start, asked.end, scope, false);
              }}>{t(scope === "one" ? "onlyThis" : "wholeSeries")}</Button>
            ))}
            <Button onClick={() => setAsked(null)}>{t("cancel")}</Button>
          </div>
        )}
        {mode === "month" ? (
          <MonthGrid month={monthOf(day)} weekStart={weekStart} weekNumbers={weekNumbers} country={holidays} lang={lang} events={shown} colorOf={colorOf} movable={movable}
            onOpen={(event) => void open(event)} onDay={openDay} onMenu={eventMenu} onCreate={(one) => create(newEvent(goodStart(one)))} onMove={move} />
        ) : mode === "list" ? (
          <EventList from={from} events={shown} sources={sources} loaded={planner !== null} onOpen={(event) => void open(event)} onMenu={eventMenu} />
        ) : (
          <TimeGrid key={mode} columns={columns} events={shown} workHours={workHours} secondZone={secondZone} colorOf={colorOf} movable={movable}
            onOpen={(event) => void open(event)} onCreate={(start, end, collection) => create(newEvent(start, end), collection)} onMove={move} onDay={openDay} onMenu={eventMenu}
            onWholeDay={(one, collection) => create(newEvent(one, addDays(one, 1), true), collection)} />
        )}
      </div>
      <div className="cal-side">
        <span className="settings-sub cal-side-title">{t("calendars")}</span>
        {collections.map((one) => <CalendarLine key={one.id} collection={one} name={nameOf(one, accounts, t("thisComputer"))} on={!hidden.includes(one.id)}
          onOnly={() => changeSettings({hidden: collections.filter((other) => other.id !== one.id).map((other) => other.id)})} />)}
        <Problems part="calendar" />
        {adding === null && (
          <div className="cal-actions">
            <Button onClick={() => setAdding("calendar")}>{t("newCalendar")}</Button>
            <Button onClick={() => setAdding("link")}>{t("subscribeLink")}</Button>
            <Button disabled={!target} onClick={() => target && void importFile(target.id)}>{t("importIcs")}</Button>
            {mode === "day" && visible.length > 1 && <Button active={sideBySide} onClick={() => changeSettings({sideBySide: !sideBySide})}>{t("sideBySide")}</Button>}
          </div>
        )}
        {adding && <AddCalendar link={adding === "link"} color={COLORS[collections.length % COLORS.length]!} onClose={() => setAdding(null)} />}
      </div>
    </div>
  );
}

function CalendarLine({collection, name, on, onOnly}: {onOnly: () => void; collection: Collection; name: string; on: boolean}) {
  const t = useText();
  const [open, setOpen] = useState(false);
  const own = collection.account === 0;
  const toggle = () => {
    const {hidden} = getState().settings;
    changeSettings({hidden: on ? [...hidden, collection.id] : hidden.filter((id) => id !== collection.id)});
  };
  const change = (next: {color?: string; remove?: boolean}) =>
    void ask("planner/collection", {id: collection.id, account: 0, kind: "calendar", name: collection.name, color: collection.color, ...next}).catch(showFailure);

  return (
    <div className="cal-line-box">
      <div className="cal-line" onContextMenu={(event) => openMenu(event, [
        {text: "showOnly", run: onOnly},
        {text: "saveIcs", run: () => void exportFile({collection: collection.id})},
        own && collection.name !== "" && "line",
        own && collection.name !== "" && {text: "doDelete", hot: true, sure: true, run: () => change({remove: true})},
      ])}>
        <button className="cal-toggle" onClick={toggle}>
          <div className={`cal-check${on ? " cal-check-on" : ""}`} style={{borderColor: colorOfCollection(collection), backgroundColor: on ? colorOfCollection(collection) : undefined}} />
          <span className="cal-line-name">{name}</span>
        </button>
        <button className="cal-plus" onClick={() => setOpen(!open)}><span>...</span></button>
      </div>
      {collection.problem && <span className="form-hint form-warn">{t(errorKey(collection.problem))}</span>}
      {open && (
        <div className="cal-actions">
          <Button onClick={() => void exportFile({collection: collection.id})}>{t("saveIcs")}</Button>
          {own && <div className="setting-options">{COLORS.map((color) => <button key={color} className="cal-color" style={{backgroundColor: color}} onClick={() => change({color})} />)}</div>}
          {own && collection.name !== "" && <Button kind="hot" onClick={() => change({remove: true})}>{t("doDelete")}</Button>}
        </div>
      )}
    </div>
  );
}

function AddCalendar({link, color, onClose}: {link: boolean; color: string; onClose: () => void}) {
  const t = useText();
  const [name, setName] = useState("");
  const [url, setUrl] = useState("");
  const ready = name.trim() !== "" && (!link || /^(https|webcals?):\/\//i.test(url.trim()));
  const add = async () => {
    if (!ready) return;
    try {
      if (link) await ask("planner/subscribe", {url: url.trim(), name: name.trim(), color});
      else await ask("planner/collection", {account: 0, kind: "calendar", name: name.trim(), color});
      onClose();
    } catch (error) {
      showFailure(error);
    }
  };

  return (
    <div className="cal-add-form">
      <Field label={t("name")} value={name} autoFocus onChange={setName} onEnter={() => void add()} />
      {link && <Field label={t("webLink")} value={url} placeholder="https://" onChange={setUrl} onEnter={() => void add()} />}
      <div className="setting-options">
        <Button kind="main" disabled={!ready} onClick={() => void add()}>{t("add")}</Button>
        <Button onClick={onClose}>{t("cancel")}</Button>
      </div>
    </div>
  );
}

function EventList({from, events, sources, loaded, onOpen, onMenu}: {
  from: number; events: readonly PlannerEvent[]; sources: ReadonlyMap<number, Collection>; loaded: boolean; onOpen: (event: PlannerEvent) => void;
  onMenu: (at: CrPointerEvent, event: PlannerEvent, start: number) => void;
}) {
  const t = useText();
  const {lang, holidays} = useStore((state) => state.settings);
  const days = Array.from({length: LIST_DAYS}, (_, index) => addDays(from, index)).map((day) => ({
    day, feast: holiday(day, holidays), items: events.filter((event) => event.start < addDays(day, 1) && (event.end > day || event.start >= day)),
  })).filter(({feast, items}) => feast || items.length > 0);

  return (
    <div className="scroller cal-list">
      {days.map(({day, feast, items}) => (
        <div key={day} className="planner-day">
          <span className="planner-date">{`${dayLabel(day, lang)}${feast ? `  ${feast}` : ""}`}</span>
          {items.map((event) => (
            <button key={`${event.id}-${event.start}`} className="planner-line" onClick={() => onOpen(event)} onContextMenu={(at) => onMenu(at, event, event.start)}>
              <div className="swatch planner-swatch" style={{backgroundColor: colorOfCollection(sources.get(event.collection))}} />
              <span className="planner-time">{event.allDay || event.end - event.start >= 24 * HOUR ? t("allDay") : `${clockText(event.start)} - ${clockText(event.end)}`}</span>
              <span className={`planner-title${event.cancelled ? " done" : ""}`}>{event.title || t("noTitle")}</span>
              <span className="planner-note">{event.place || sources.get(event.collection)?.name}</span>
            </button>
          ))}
        </div>
      ))}
      {loaded && days.length === 0 && <span className="empty">{t("plannerEmpty")}</span>}
    </div>
  );
}
