import {useState} from "react";
import {ask} from "../host";
import {HOUR, MINUTE} from "../dates";
import {dispatch} from "../mailWindow";
import {when} from "../planner";
import {getState, setReminders, showFailure, useStore} from "../store";
import type {Reminder} from "../types";
import {useText} from "../useText";
import Button from "./Button";

const SHOWN = 3;

export async function snooze(items: readonly Reminder[], until: number): Promise<void> {
  const gone = new Set(items.map((item) => `${item.id}-${item.start}`));
  setReminders(getState().reminders.filter((item) => !gone.has(`${item.id}-${item.start}`)));
  try {
    await Promise.all(items.map((item) => ask("planner/snooze", {id: item.id, at: item.start, until})));
  } catch (error) {
    showFailure(error);
  }
}

// A strip under the title bar, so that it is never hidden behind the mail.
export default function Reminders() {
  const t = useText();
  const reminders = useStore((state) => state.reminders);
  const [open, setOpen] = useState(0);
  if (reminders.length === 0) return null;

  return (
    <div className="reminders">
      {reminders.slice(0, SHOWN).map((item) => (
        <div key={`${item.id}-${item.start}`} className="reminder">
          <span className="reminder-title">{item.title || t("noTitle")}</span>
          <span className="planner-note">{`${when(item)}${item.place ? `  ${item.place}` : ""}`}</span>
          {item.link && <Button onClick={() => dispatch({type: "link/open", url: item.link})}>{t("joinOnline")}</Button>}
          {open === item.id ? (
            <>
              {([[5, "5 min"], [15, "15 min"], [60, "1 h"], [24 * 60, "1 d"]] as const).map(([minutes, text]) => (
                <Button key={text} onClick={() => {
                  setOpen(0);
                  void snooze([item], Date.now() + minutes * MINUTE);
                }}>{text}</Button>
              ))}
              {item.start - Date.now() > 5 * MINUTE && item.start - Date.now() < 24 * HOUR && <Button onClick={() => void snooze([item], item.start)}>{t("atStart")}</Button>}
            </>
          ) : <Button onClick={() => setOpen(item.id)}>{t("doSnooze")}</Button>}
          <Button kind="main" onClick={() => void snooze([item], 0)}>{t("dismiss")}</Button>
        </div>
      ))}
      {reminders.length > SHOWN && (
        <div className="reminder">
          <span className="reminder-title">{`+${reminders.length - SHOWN}`}</span>
          <Button onClick={() => void snooze(reminders, 0)}>{t("dismissAll")}</Button>
        </div>
      )}
    </div>
  );
}
