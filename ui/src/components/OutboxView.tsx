import {openDraft, takeBack, throwAway} from "../compose";
import {errorKey, longDate, type TextKey} from "../i18n";
import {openMenu} from "../menu";
import {useText} from "../useText";
import {setView, useStore} from "../store";
import type {OutboxItem} from "../types";
import Button from "./Button";

const STATES: Record<OutboxItem["state"], TextKey> = {
  draft: "stateDraft", waiting: "stateWaiting", sending: "stateSending", sent: "stateSent", failed: "stateFailed",
};

function Item({item}: {item: OutboxItem}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const {id, state} = item;

  return (
    <div className="outbox-item" onContextMenu={(event) => openMenu(event, [
      (state === "draft" || state === "failed") && {text: "openDraft", run: () => void openDraft(id)},
      state === "waiting" && {text: "stopSending", run: () => void takeBack(id)},
      state !== "sending" && {text: "discard", hot: true, sure: true, run: () => void throwAway(id)},
    ])}>
      <div className="outbox-text">
        <span className="outbox-subject">{item.subject || t("noSubject")}</span>
        <span className="outbox-note">{`${item.to || t("nobody")}  ·  ${t(STATES[state])} ${longDate(state === "waiting" ? item.due : item.updated, lang)}`}</span>
        {item.error && <span className="dialog-problem outbox-problem">{`${t(errorKey(item.error))} ${item.detail}`}</span>}
      </div>
      {(state === "draft" || state === "failed") && <Button kind="main" onClick={() => void openDraft(id)}>{t("openDraft")}</Button>}
      {state === "waiting" && <Button kind="main" onClick={() => void takeBack(id)}>{t("stopSending")}</Button>}
      {state !== "sending" && <Button kind="hot" onClick={() => void throwAway(id)}>{t("discard")}</Button>}
    </div>
  );
}

export default function OutboxView() {
  const t = useText();
  const items = useStore((state) => state.outbox);

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t("outbox")}</span>
        <Button keys="Esc" onClick={() => setView("mail")}>{t("back")}</Button>
      </div>
      {items.length === 0 && <span className="empty-text">{t("emptyOutbox")}</span>}
      {items.map((item) => <Item key={item.id} item={item} />)}
    </div>
  );
}
