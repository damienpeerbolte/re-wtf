import {useEffect, useState} from "react";
import {atMinute, clockText, dateText, parseClock, parseDate} from "../dates";
import {ask} from "../host";
import {answerWords, canChange, ofKind, usePlanner, when} from "../planner";
import {addDays} from "../dates";
import {setPending, setView, showFailure, showToast, useStore} from "../store";
import type {Invitation} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import {nameOf, statusText} from "./EventForm";
import Field from "./Field";
import Select from "./Select";

export default function InvitationBar({mail}: {mail: number}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const [invitation, setInvitation] = useState<Invitation | null>(null);
  const [collection, setCollection] = useState(0);
  const [comment, setComment] = useState("");
  const [other, setOther] = useState<{day: string; from: string; to: string} | null>(null);
  const [busy, setBusy] = useState(false);
  const day = addDays(invitation?.event.start ?? Date.now(), 0);
  const planner = usePlanner(day, addDays(day, 1));

  useEffect(() => {
    let stale = false;
    ask("planner/invitation", {mail}).then((found) => !stale && setInvitation(found), () => undefined); // an attachment that is no invitation

    return () => {
      stale = true;
    };
  }, [mail]);

  if (!invitation) return null;
  const {event, method, status, item} = invitation;
  const calendars = ofKind(planner?.collections ?? [], "calendar").filter(canChange);
  const chosen = collection || calendars[0]?.id;
  const clash = (planner?.events ?? []).find((one) => !one.free && !one.cancelled && one.id !== item && !one.allDay && one.start < event.end && one.end > event.start);

  const accept = async (answer: "accepted" | "tentative" | "declined" | "counter" | "remove") => {
    let times: {start: number; end: number} | undefined;
    if (answer === "counter" && other) {
      const date = parseDate(other.day);
      const from = parseClock(other.from);
      const to = parseClock(other.to);
      if (date === null || from === null || to === null || to <= from) return;
      times = {start: atMinute(date, from), end: atMinute(date, to)};
    }
    setBusy(true);
    try {
      await ask("planner/accept", {
        mail, status: answer, collection: chosen, comment, ...times,
        ...(answer !== "remove" && {words: answerWords(event, answer, times ? [when({...times, allDay: false}), comment].filter(Boolean).join("\n") : comment)}),
      });
      showToast(answer === "remove" ? "deleted" : answer === "counter" ? "proposedTime" : statusText(answer));
      setOther(null);
      setInvitation(await ask("planner/invitation", {mail}));
    } catch (error) {
      showFailure(error);
    }
    setBusy(false);
  };

  return (
    <div className="invitation">
      <span className="reminder-title">{event.title || t("noTitle")}</span>
      <span>{`${when(event)}${event.place ? `  ${event.place}` : ""}`}</span>
      {method === "CANCEL" && <span className="form-warn">{t("invitationCancelled")}</span>}
      {method === "REPLY" && event.people.map((one) => <span key={one.address}>{`${one.name || one.address}: ${t(statusText(one.status || "needs-action"))}`}</span>)}
      {method === "REQUEST" && status && status !== "needs-action" && <span className="form-hint">{t(statusText(status))}</span>}
      {method === "REQUEST" && clash && <span className="form-hint form-warn">{`${t("clash")}: ${clash.title || t("noTitle")} ${clockText(clash.start)} - ${clockText(clash.end)}`}</span>}
      {(method === "REQUEST" || method === "PUBLISH") && (
        <>
          {other && (
            <div className="cal-moment">
              <Field label={t("onDate")} value={other.day} onChange={(day) => setOther({...other, day})} />
              <Field label={t("startsAt")} value={other.from} onChange={(from) => setOther({...other, from})} />
              <Field label={t("endsAt")} value={other.to} onChange={(to) => setOther({...other, to})} />
            </div>
          )}
          {method === "REQUEST" && <input className="field-input" value={comment} placeholder={t("comment")} onChange={(event) => setComment(event.target.value ?? "")} />}
          <div className="setting-options">
            {other ? (
              <>
                <Button kind="main" disabled={busy} onClick={() => void accept("counter")}>{t("propose")}</Button>
                <Button onClick={() => setOther(null)}>{t("cancel")}</Button>
              </>
            ) : (
              <>
                <Button kind="main" disabled={busy || !chosen} onClick={() => void accept("accepted")}>{t(method === "PUBLISH" ? "add" : "accept")}</Button>
                {method === "REQUEST" && (
                  <>
                    <Button disabled={busy || !chosen} onClick={() => void accept("tentative")}>{t("maybe")}</Button>
                    <Button disabled={busy} onClick={() => void accept("declined")}>{t("decline")}</Button>
                    {!event.allDay && <Button onClick={() => setOther({day: dateText(event.start), from: clockText(event.start), to: clockText(event.end)})}>{t("proposeOther")}</Button>}
                  </>
                )}
              </>
            )}
            {item === 0 && calendars.length > 1 && <Select value={chosen!} options={calendars.map((one) => [one.id, nameOf(one, accounts, t("thisComputer"))] as const)} onChange={setCollection} />}
          </div>
        </>
      )}
      <div className="setting-options">
        {method === "CANCEL" && item > 0 && <Button disabled={busy} onClick={() => void accept("remove")}>{t("removeFromCalendar")}</Button>}
        {method === "COUNTER" && <span>{t("proposedTime")}</span>}
        <Button onClick={() => {
          setPending({at: event.start});
          setView("calendar");
        }}>{t("showDay")}</Button>
      </div>
    </div>
  );
}
