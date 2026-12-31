import {useText} from "../useText";
import {getMail} from "../mailbox";
import {closeReader, moveSelected, setDialog, setUnread, targets, toggleFlag, togglePin, undo, useStore} from "../store";
import Button from "./Button";

export default function Toolbar() {
  const t = useText();
  const selected = useStore((state) => state.selected);
  const reading = useStore((state) => state.reading && state.settings.pane === "off");
  const canUndo = useStore((state) => state.canUndo);
  useStore((state) => state.revision); // the labels depend on the mail itself

  const mails = (selected.size > 0 ? targets() : []).slice(0, 500).map(getMail);
  const none = mails.length === 0;
  const allUnread = !none && mails.every((mail) => mail.unread);
  const allFlagged = !none && mails.every((mail) => mail.flagged);
  const allPinned = !none && mails.every((mail) => mail.pinned);

  return (
    <div className="toolbar">
      {reading && <Button keys="Esc" onClick={closeReader}>{t("back")}</Button>}
      <Button kind="main" disabled={none} onClick={() => moveSelected("archive")}>{t("doArchive")}</Button>
      <Button kind="hot" disabled={none} keys="Del" onClick={() => moveSelected("trash")}>{t("doDelete")}</Button>
      <Button disabled={none} onClick={() => moveSelected("spam")}>{t("doJunk")}</Button>
      <Button disabled={none} onClick={() => setDialog({kind: "move"})}>{t("doMove")}</Button>
      <Button disabled={none} onClick={() => setDialog({kind: "snooze"})}>{t("doSnooze")}</Button>
      <Button disabled={none} onClick={() => setDialog({kind: "labels"})}>{t("doLabel")}</Button>
      <Button disabled={none} onClick={() => setUnread(!allUnread)}>{t(allUnread ? "doRead" : "doUnread")}</Button>
      <Button disabled={none} onClick={toggleFlag}>{t(allFlagged ? "doUnflag" : "doFlag")}</Button>
      <Button disabled={none} onClick={togglePin}>{t(allPinned ? "doUnpin" : "doPin")}</Button>
      <Button disabled={none} onClick={() => setDialog({kind: "more"})}>{t("more")}</Button>
      <Button disabled={!canUndo} keys="Ctrl+Z" onClick={undo}>{t("doUndo")}</Button>
    </div>
  );
}
