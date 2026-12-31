// What Windows shows of the app: notifications, the icon in the tray and the count on the taskbar.
import * as compose from "./compose";
import {ask} from "./host";
import {translator} from "./i18n";
import {getMail, hasMail, UNIFIED} from "./mailbox";
import {dispatch} from "./mailWindow";
import {isQuiet} from "./quiet";
import {alarms, arrivals, changeMail, folderOf, getState, openFolder, revealMail, setPending, setView, showFailure} from "./store";
import {snooze} from "./components/Reminders";
import {MINUTE} from "./dates";
import {when} from "./planner";
import type {ShellClick} from "./bridge";
import type {Reminder} from "./types";

const MAX_SEPARATE = 3; // more new mail at once becomes one notification

export function announce(ids: readonly number[], snoozed: boolean): void {
  const {settings} = getState();
  if (!settings.notify || isQuiet(settings.quiet, new Date().getHours())) return;
  const inbox = folderOf("inbox");
  const mails = ids.filter(hasMail).map(getMail).filter((mail) =>
    (mail.unread || snoozed) && mail.folder === inbox(mail) && !settings.muted.includes(mail.account));
  if (mails.length === 0) return;
  const t = translator(settings.lang, settings.tone);
  const silent = !settings.sound;

  if (mails.length > MAX_SEPARATE) {
    const names = [...new Set(mails.map((mail) => mail.from || mail.address))].slice(0, 4).join(", ");
    dispatch({type: "shell/notify", id: "0", title: `${mails.length} ${t("newMails")}`, text: names, actions: [], silent});

    return;
  }
  for (const mail of mails) {
    dispatch({
      type: "shell/notify", id: String(mail.id), silent,
      title: mail.from || mail.address || t("noSender"), text: mail.subject || t("noSubject"), detail: mail.preview,
      actions: [{id: "reply", label: t("reply")}, {id: "archive", label: t("doArchive")}, {id: "trash", label: t("doDelete")}],
    });
  }
}
arrivals.add(announce);

const REMINDER = "event-";
const announced = new Set<string>();

// An appointment is not new mail: a reminder also sounds in quiet hours.
export function remind(items: readonly Reminder[]): void {
  const {settings} = getState();
  const t = translator(settings.lang, settings.tone);
  for (const item of items) {
    const key = `${item.id}-${item.start}`;
    if (announced.has(key)) continue;
    announced.add(key);
    dispatch({type: "shell/notify", id: REMINDER + key, silent: !settings.sound, title: item.title || t("noTitle"), text: when(item), detail: item.place, actions: [{id: "later", label: t("remindLater")}, {id: "dismiss", label: t("dismiss")}]});
  }
}
alarms.add(remind);

function reminderClicked(action: string, key: string): void {
  announced.delete(key);
  const item = getState().reminders.find((one) => `${one.id}-${one.start}` === key);
  if (!item) return setView("calendar");
  if (action === "later") void snooze([item], Date.now() + 10 * MINUTE);
  else if (action === "dismiss") void snooze([item], 0);
  else {
    setPending({at: item.start});
    setView("calendar");
  }
}

export function clicked({action, id}: ShellClick): void {
  if (id.startsWith(REMINDER)) return reminderClicked(action, id.slice(REMINDER.length));
  const mail = Number(id);
  if (!hasMail(mail)) return openFolder(UNIFIED);
  if (action === "archive" || action === "trash") {
    const goal = folderOf(action)(getMail(mail));
    if (goal) changeMail([{id: mail, folder: goal}], action === "trash" ? "deleted" : "archived");
  } else {
    revealMail(mail);
    if (action === "reply") void compose.answer("reply", mail);
  }
}

export function updateTray(): void {
  const {settings} = getState();
  const t = translator(settings.lang, settings.tone);
  dispatch({type: "shell/tray", on: settings.tray, open: t("openApp"), write: t("writeMail"), quit: t("quit")});
}

export async function openLaunchLink(): Promise<void> {
  try {
    const {mailto} = await ask("app/launch", undefined);
    if (mailto) compose.writeTo(mailto);
  } catch (error) {
    showFailure(error);
  }
}
