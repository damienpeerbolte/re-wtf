import {useEffect, useState} from "react";
import {addDays, atMinute, clockText, dateText, HOUR, minuteOf, parseClock, parseDate} from "../dates";
import {ask, failureOf} from "../host";
import {errorKey} from "../i18n";
import {dispatch} from "../mailWindow";
import {allZones, answerWords, canChange, exportFile, fieldsOf, firstFree, inviteWords, when, type Scope} from "../planner";
import {showFailure, useStore} from "../store";
import type {Answer, Busy, Collection, EventFields, Failure, PlannerItem, Room} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import Field, {Row} from "./Field";
import Options from "./Options";
import Recipients from "./Recipients";
import RepeatFields from "./RepeatFields";
import Schedule from "./Schedule";
import Select from "./Select";

export type Editing = {id?: number; at?: number; collection: number; fields: EventFields; item?: PlannerItem};
type Props = {start: Editing; collections: readonly Collection[]; onClose: () => void};

const ALARMS = [-1, 0, 5, 15, 30, 60, 1440];
const ANSWERS: [Answer, "accept" | "maybe" | "decline"][] = [["accepted", "accept"], ["tentative", "maybe"], ["declined", "decline"]];
const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

export default function EventForm({start, collections, onClose}: Props) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const workHours = useStore((state) => state.settings.workHours);
  const [event, setEvent] = useState(start.fields);
  const [collection, setCollection] = useState(start.collection);
  const [day, setDay] = useState(dateText(event.start));
  const [last, setLast] = useState(dateText(event.allDay ? addDays(event.end - 1, 0) : event.end));
  const [from, setFrom] = useState(clockText(event.start));
  const [to, setTo] = useState(clockText(event.end));
  const [asking, setAsking] = useState<"save" | "remove" | null>(null);
  const [problem, setProblem] = useState<Failure | null>(null);
  const [working, setWorking] = useState(false);
  const [busy, setBusy] = useState<Busy[] | null>(null);
  const [known, setKnown] = useState(0); // the first day that busy covers
  const [comment, setComment] = useState("");
  const [rooms, setRooms] = useState<Room[] | null>(null);

  const {item} = start;
  const source = collections.find((one) => one.id === collection);
  const mine = !item || item.mine;
  const open = mine && canChange(source);
  const targets = collections.filter(canChange);
  const change = (next: Partial<EventFields>) => setEvent({...event, ...next});
  const owner = accounts.find((one) => one.id === source?.account)?.config;
  const hasRooms = owner?.signIn?.provider === "microsoft" && owner.parts?.includes("rooms");
  const findRooms = async () => {
    try {
      setRooms((await ask("planner/rooms", {account: source!.account})).items);
    } catch (error) {
      showFailure(error);
    }
  };
  // A room is a guest that answers by itself. One at a time.
  const book = (address: string) => {
    const known = new Set((rooms ?? []).map((one) => one.address.toLowerCase()));
    const room = rooms?.find((one) => one.address === address);
    const people = event.people.filter((one) => !known.has(one.address.toLowerCase()));
    const oldPlace = event.place === "" || (rooms ?? []).some((one) => one.name === event.place);
    change({people: room ? [...people, {name: room.name, address: room.address}] : people, ...(oldPlace && {place: room?.name ?? ""})});
  };

  // The four fields together make the start and end; null when one of them says nothing.
  const times = (): {start: number; end: number} | null => {
    const first = parseDate(day);
    const final = parseDate(last);
    if (first === null || final === null) return null;
    if (event.allDay) return final >= first ? {start: first, end: addDays(final, 1)} : null;
    const opens = parseClock(from);
    const closes = parseClock(to);
    if (opens === null || closes === null) return null;
    const span = {start: atMinute(first, opens), end: atMinute(final, closes)};

    return span.end >= span.start ? span : null;
  };
  const span = times();
  const setSpan = (first: number, end: number) => {
    setDay(dateText(first));
    setLast(dateText(end));
    setFrom(clockText(first));
    setTo(clockText(end));
  };
  // A later start takes the end along.
  const setStart = (nextDay: string, nextFrom: string) => {
    const first = parseDate(nextDay);
    const opens = parseClock(nextFrom);
    if (span && first !== null && opens !== null) {
      const begin = atMinute(first, event.allDay ? 0 : opens);
      const end = begin + (span.end - span.start);
      setLast(dateText(event.allDay ? end - 1 : end));
      setTo(clockText(end));
    }
    setDay(nextDay);
    setFrom(nextFrom);
  };

  const people = event.people.map((one) => one.address).join(" ");
  useEffect(() => setBusy(null), [people]);

  const run = async (work: () => Promise<unknown>) => {
    setWorking(true);
    setProblem(null);
    try {
      await work();
      onClose();
    } catch (error) {
      setProblem(failureOf(error));
      setWorking(false);
    }
  };
  const save = (scope: Scope) => {
    if (!span) return;
    const fields = {...event, ...span};
    const invited = fields.people.length > 0 || (item?.people.length ?? 0) > 0;
    void run(() => ask("planner/save", {
      collection, ...(start.id !== undefined && {id: start.id, at: start.at ?? 0, scope}), event: fields, ...(invited && {words: inviteWords(fields, start.id === undefined)}),
    }));
  };
  const remove = (scope: Scope) => run(() => ask("planner/remove", {
    id: start.id!, at: start.at ?? 0, scope, ...(mine && event.people.length > 0 && {words: inviteWords(event, false)}),
  }));
  const respond = (status: Answer) => run(() => ask("planner/respond", {
    id: start.id!, at: start.at ?? 0, scope: item?.repeats && asking === null && start.at ? "one" : "all", status, comment, words: answerWords(event, status, comment),
  }));
  const press = (what: "save" | "remove") => {
    if (item?.repeats && (what === "remove" || same(event.rule, item.rule))) setAsking(what);
    else if (what === "save") save("all");
    else if (event.people.length > 0) setAsking("remove");
    else void remove("all");
  };

  const pick = (first: number) => {
    if (!span) return;
    setSpan(first, first + (span.end - span.start));
    if (first < known || first >= addDays(known, 15)) void check(false, first);
  };

  const account = source?.account || (accounts[0]?.id ?? 0);
  const check = async (find: boolean, start = span?.start) => {
    if (!span || start === undefined) return;
    const first = addDays(start, 0);
    try {
      const {items} = await ask("planner/busy", {account, addresses: event.people.map((one) => one.address), from: first, to: addDays(first, 15)});
      if (find) {
        const free = firstFree(items.flatMap((one) => one.times), Math.max(Date.now(), first), Math.max(span.end - span.start, HOUR / 4), workHours);
        if (free) setSpan(free, free + (span.end - span.start));
      }
      setKnown(first);
      setBusy(items);
    } catch (error) {
      showFailure(error);
    }
  };

  const changed = !same(event, start.fields) || !same(span, {start: start.fields.start, end: start.fields.end}) || collection !== start.collection;

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t(start.id === undefined ? "newEvent" : "event")}</span>
        <div className="setting-options">
          {open && <Button kind="main" disabled={working || !span || !changed} onClick={() => press("save")}>{t(event.people.length > 0 ? "saveAndSend" : "save")}</Button>}
          <Button onClick={onClose}>{t("back")}</Button>
        </div>
      </div>
      {problem && (
        <div className="form-problem">
          <span className="form-problem-title">{t(errorKey(problem.code))}</span>
          {problem.detail && <span className="form-detail">{problem.detail}</span>}
        </div>
      )}
      {!open && (
        <div className="form-part">
          <span className="settings-sub">{event.title || t("noTitle")}</span>
          <span>{when(event)}</span>
          {event.place && <span>{event.place}</span>}
          {item && item.organizer.address && <span className="form-hint">{`${t("organizer")}: ${item.organizer.name || item.organizer.address}`}</span>}
          {event.text && <span className="cal-body">{event.text}</span>}
          {event.people.map((one) => <span key={one.address} className="form-hint">{`${one.name || one.address}  ${one.status ? t(statusText(one.status)) : ""}`}</span>)}
        </div>
      )}
      {!open && item && !item.mine && canChange(source) && (
        <>
          <Field label={t("comment")} value={comment} onChange={setComment} />
          <div className="setting-options">
            {ANSWERS.map(([status, text]) => <Button key={status} disabled={working} onClick={() => void respond(status)}>{t(text)}</Button>)}
          </div>
        </>
      )}
      {open && (
        <>
          <div className="form-part">
            <Field label={t("title")} value={event.title} autoFocus={start.id === undefined} onChange={(title) => change({title})} />
            <Row label={t("calendar")}>
              <Select value={collection} options={targets.map((one) => [one.id, nameOf(one, accounts, t("thisComputer"))] as const)} onChange={setCollection} />
            </Row>
            <Options label={t("allDay")} value={event.allDay} options={[[false, t("off")], [true, t("on")]]} onChange={(allDay) => {
              change({allDay});
              if (!allDay && from === to) {
                setFrom("09:00");
                setTo("10:00");
              }
            }} />
            <Row label={t("startsAt")}>
              <div className="cal-moment">
                <input className="field-input cal-day-input" value={day} onChange={(change) => setStart(change.target.value ?? "", from)} />
                {!event.allDay && <input className="field-input cal-clock-input" value={from} onChange={(change) => setStart(day, change.target.value ?? "")} />}
              </div>
            </Row>
            <Row label={t("endsAt")}>
              <div className="cal-moment">
                <input className="field-input cal-day-input" value={last} onChange={(change) => setLast(change.target.value ?? "")} />
                {!event.allDay && <input className="field-input cal-clock-input" value={to} onChange={(change) => setTo(change.target.value ?? "")} />}
              </div>
            </Row>
            {!span && <span className="form-hint form-warn">{t("badTimes")}</span>}
            <RepeatFields rule={event.rule} start={span?.start ?? event.start} allDay={event.allDay} onChange={(rule) => change({rule})} />
            {!event.allDay && <Zone value={event.zone} onChange={(zone) => change({zone})} />}
            <Field label={t("place")} value={event.place} onChange={(place) => change({place})} />
            {(source?.service === "microsoft" || source?.service === "google") && !event.link && (
              <Options label={t(source.service === "microsoft" ? "teams" : "meet")} value={event.online} options={[[false, t("off")], [true, t("on")]]} onChange={(online) => change({online})} />
            )}
            <Options label={t("remind")} value={event.alarm} onChange={(alarm) => change({alarm})}
              options={[...new Set([...ALARMS, event.alarm])].map((minutes) => [minutes, alarmText(minutes, t)])} />
            <Options label={t("showAs")} value={event.free} options={[[false, t("busy")], [true, t("freeTime")]]} onChange={(free) => change({free})} />
            <Options label={t("private")} value={event.secret} options={[[false, t("off")], [true, t("on")]]} onChange={(secret) => change({secret})} />
            <Row label={t("fieldText")}><textarea className="field-input organize-text" value={event.text} onChange={(change) => setEvent({...event, text: change.target.value ?? ""})} /></Row>
          </div>
          {(source?.account !== 0 || event.people.length > 0) && <div className="form-part cal-guests">
            <Recipients label={t("guests")} people={event.people} onChange={(people) => change({people})} />
            {hasRooms && (
              <Row label={t("room")}>
                {rooms === null ? <Button onClick={() => void findRooms()}>{t("showRooms")}</Button> : rooms.length === 0 ? <span className="form-hint">{t("noRooms")}</span> : (
                  <Select value={rooms.find((one) => event.people.some((person) => person.address.toLowerCase() === one.address.toLowerCase()))?.address ?? ""}
                    options={[["", t("off")], ...rooms.map((one) => [one.address, [one.name, one.building, one.seats > 0 && `${one.seats} ${t("seats")}`].filter(Boolean).join(", ")] as const)]}
                    onChange={book} />
                )}
              </Row>
            )}
            {event.people.some((one) => one.status) && event.people.map((one) => (
              <span key={one.address} className="form-hint">{`${one.name || one.address}: ${t(statusText(one.status || "needs-action"))}`}</span>
            ))}
            {event.people.length > 0 && (
              <>
                <div className="setting-options">
                  <Button onClick={() => void check(false)}>{t("checkBusy")}</Button>
                  <Button onClick={() => void check(true)}>{t("findTime")}</Button>
                </div>
                {busy && span && busy.map((one) => {
                  const taken = one.times.some(([begin, end]) => begin < span.end && end > span.start);
                  return <span key={one.address} className={`form-hint${taken ? " form-warn" : ""}`}>{`${one.address}: ${t(!one.known ? "unknownBusy" : taken ? "busy" : "freeTime")}`}</span>;
                })}
                {busy && span && !event.allDay && <Schedule busy={busy} start={span.start} end={span.end} hours={workHours} onPick={pick} />}
                <span className="form-hint">{t("guestsHint")}</span>
              </>
            )}
          </div>}
        </>
      )}
      {asking ? (
        <div className="form-part">
          <span>{t(item?.repeats ? "whichOnes" : "sureCancel")}</span>
          <div className="setting-options">
            {item?.repeats && <Button kind="main" disabled={working} onClick={() => (asking === "save" ? save("one") : void remove("one"))}>{t("onlyThis")}</Button>}
            <Button kind={asking === "remove" ? "hot" : "plain"} disabled={working} onClick={() => (asking === "save" ? save("all") : void remove("all"))}>{t(item?.repeats ? "wholeSeries" : "doDelete")}</Button>
            <Button onClick={() => setAsking(null)}>{t("cancel")}</Button>
          </div>
        </div>
      ) : (
        <div className="setting-options">
          {event.link && <Button onClick={() => dispatch({type: "link/open", url: event.link})}>{t("joinOnline")}</Button>}
          {start.id !== undefined && <Button onClick={() => void exportFile({id: start.id!})}>{t("saveIcs")}</Button>}
          {start.id !== undefined && canChange(source) && <Button kind="hot" disabled={working} onClick={() => press("remove")}>{t("doDelete")}</Button>}
        </div>
      )}
    </div>
  );
}

function Zone({value, onChange}: {value: string; onChange: (zone: string) => void}) {
  const t = useText();
  const [text, setText] = useState(value);
  const wanted = text.trim().toLowerCase();
  const found = wanted === "" || allZones.includes(text) ? [] : allZones.filter((zone) => zone.toLowerCase().includes(wanted)).slice(0, 5);

  return (
    <>
      <Field label={t("timeZone")} value={text} placeholder={t("ownZone")} onChange={(next) => {
        setText(next);
        onChange(allZones.includes(next) ? next : "");
      }} />
      {found.length > 0 && (
        <div className="setting-options cal-found">
          {found.map((zone) => (
            <Button key={zone} onClick={() => {
              setText(zone);
              onChange(zone);
            }}>{zone}</Button>
          ))}
        </div>
      )}
    </>
  );
}

export const statusText = (status: Answer) =>
  (status === "accepted" ? "accepted" : status === "declined" ? "declined" : status === "tentative" ? "tentative" : "noAnswer");

export const nameOf = (collection: Collection, accounts: readonly {id: number; config: {address: string}}[], local: string) => {
  const address = accounts.find((one) => one.id === collection.account)?.config.address ?? "";

  return collection.name && collection.name !== address ? (address ? `${collection.name} (${address})` : collection.name) : address || local;
};

const alarmText = (minutes: number, t: ReturnType<typeof useText>): string =>
  (minutes < 0 ? t("off") : minutes === 0 ? t("atStart") : minutes % 1440 === 0 ? `${minutes / 1440} d` : minutes % 60 === 0 ? `${minutes / 60} h` : `${minutes} min`);
