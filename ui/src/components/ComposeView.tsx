import {useEffect, useState} from "react";
import {ask} from "../host";
import {addFiles, change, forwardAsFile, keepAsTemplate, leave, removeFile, saveNow, send, sendersOf, setPlain, setSender, throwAway, useCompose, type Draft} from "../compose";
import {type TextKey} from "../i18n";
import {useText} from "../useText";
import {setEditorArea} from "../mailWindow";
import {fileSize} from "../names";
import {setView, useStore} from "../store";
import {useNodeRect} from "../useNodeRect";
import Button from "./Button";
import FormatBar from "./FormatBar";
import Icon from "./Icon";
import MergePanel from "./MergePanel";
import Recipients from "./Recipients";

type Panel = "from" | "later" | "options" | "template" | "merge";

const HOUR = 3_600_000;

function dayAt(days: number, hour: number): number {
  const date = new Date();
  date.setDate(date.getDate() + days);

  return date.setHours(hour, 0, 0, 0);
}

function parseMoment(text: string): number | null {
  const parts = /^(\d{4})-(\d{1,2})-(\d{1,2})[ T]+(\d{1,2}):(\d{2})$/.exec(text.trim())?.slice(1).map(Number);
  if (!parts) return null;
  const date = new Date(parts[0], parts[1] - 1, parts[2], parts[3], parts[4]);
  const real = date.getMonth() === parts[1] - 1 && date.getDate() === parts[2] && date.getHours() === parts[3];

  return real && date.getTime() > Date.now() ? date.getTime() : null;
}

function Later({onPick}: {onPick: (at: number) => void}) {
  const t = useText();
  const [text, setText] = useState("");
  const [wrong, setWrong] = useState(false);
  const toMonday = (8 - new Date().getDay()) % 7 || 7;
  const moments: [TextKey, number][] = [
    ["inAnHour", Date.now() + HOUR], ["tonight", dayAt(0, 18)], ["tomorrowMorning", dayAt(1, 8)], ["mondayMorning", dayAt(toMonday, 8)],
  ];
  const own = () => {
    const at = parseMoment(text);
    if (at === null) setWrong(true);
    else onPick(at);
  };

  return (
    <>
      {moments.filter(([, at]) => at > Date.now()).map(([key, at]) => <Button key={key} onClick={() => onPick(at)}>{t(key)}</Button>)}
      <input className="field-input format-input" value={text} placeholder={t("dateHint")} onChange={(event) => setText(event.target.value ?? "")} onKeyDown={(event) => event.key === "Enter" && own()} />
      <Button kind="main" onClick={own}>{t("sendLater")}</Button>
      {wrong && <span className="format-label">{t("noDate")}</span>}
    </>
  );
}

const optionsIn = (text: string) => [...new Set(text.split(/[,;]/).map((option) => option.trim().slice(0, 60)).filter(Boolean))].slice(0, 10);

// Says beforehand who cannot be reached safely, instead of only when you send.
function Security({content}: {content: Draft["content"]}) {
  const t = useText();
  const [status, setStatus] = useState<{sign: boolean; missing: string[]} | null>(null);
  const {sign, encrypt} = content;
  const addresses = [...content.to, ...content.cc, ...content.bcc].map((one) => one.address).join(" ");
  const from = content.from.address;

  useEffect(() => {
    if (!sign && !encrypt) return;
    let stale = false;
    ask("secure/status", {from, addresses: addresses.split(" ").filter(Boolean)}).then((found) => !stale && setStatus(found), () => undefined);

    return () => {
      stale = true;
    };
  }, [sign, encrypt, from, addresses]);

  if (!sign && !encrypt) return null;
  const problems = [
    ...(sign && status && !status.sign ? [`${t("noOwnCertificate")} ${from}.`] : []),
    ...(encrypt && status && status.missing.length > 0 ? [`${t("noCertificateFor")} ${status.missing.join(", ")}.`] : []),
    ...(encrypt && content.bcc.length > 0 ? [t("errBcc")] : []),
  ];

  return (
    <div className={`notice${problems.length > 0 ? " notice-hot" : ""}`}>
      <span className="notice-text">{problems.length > 0 ? problems.join(" ") : t(encrypt ? "willEncrypt" : "willSign")}</span>
    </div>
  );
}

function Options({draft: {content}}: {draft: Draft}) {
  const t = useText();
  const [votes, setVotes] = useState((content.votes ?? []).join(", "));
  const vote = (text: string) => {
    setVotes(text);
    change({votes: optionsIn(text)});
  };

  return (
    <>
      <span className="format-label">{t("priority")}</span>
      {([["high", "high"], ["", "normal"], ["low", "low"]] as const).map(([value, text]) => (
        <Button key={text} active={content.priority === value} onClick={() => change({priority: value})}>{t(text)}</Button>
      ))}
      <span className="format-label">{t("sensitivity")}</span>
      {([["", "normal"], ["Personal", "forPersonal"], ["Private", "forPrivate"], ["Company-Confidential", "forConfidential"]] as const).map(([value, text]) => (
        <Button key={text} active={content.sensitivity === value} onClick={() => change({sensitivity: value})}>{t(text)}</Button>
      ))}
      <Button active={content.receipt} onClick={() => change({receipt: !content.receipt})}>{t("readReceipt")}</Button>
      <Button active={content.delivery} onClick={() => change({delivery: !content.delivery})}>{t("deliveryReceipt")}</Button>
      <Button active={content.plain} onClick={() => setPlain(!content.plain)}>{t("plainText")}</Button>
      <Button active={content.sign === true} onClick={() => change({sign: !content.sign})}>{t("sign")}</Button>
      <Button active={content.encrypt === true} onClick={() => change({encrypt: !content.encrypt})}>{t("encrypt")}</Button>
      <span className="format-label">{t("voting")}</span>
      <Button onClick={() => vote(t("yesNo"))}>{t("yesNo")}</Button>
      <input className="field-input format-input" value={votes} placeholder={t("votingHint")} onChange={(event) => vote(event.target.value ?? "")} />
    </>
  );
}

function Template({onDone}: {onDone: () => void}) {
  const t = useText();
  const [name, setName] = useState("");
  const keep = () => {
    if (name.trim()) void keepAsTemplate(name.trim()).then(onDone);
  };

  return (
    <>
      <input className="field-input format-input" value={name} placeholder={t("nameLabel")} onChange={(event) => setName(event.target.value ?? "")} onKeyDown={(event) => event.key === "Enter" && keep()} />
      <Button kind="main" disabled={!name.trim()} onClick={keep}>{t("keepTemplate")}</Button>
    </>
  );
}

function Compose({draft}: {draft: Draft}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const problem = useCompose((state) => state.problem);
  const warnings = useCompose((state) => state.warnings);
  const busy = useCompose((state) => state.busy);
  const [panel, setPanel] = useState<Panel | null>(null);
  const {content, files} = draft;
  const [more, setMore] = useState(content.cc.length + content.bcc.length > 0);
  const [sure, setSure] = useState(false);
  const [later, setLater] = useState<number | undefined>(undefined); // chosen before a warning came up
  const editor = useNodeRect(setEditorArea);
  const senders = accounts.flatMap((account) => sendersOf(account).map((from) => ({account, from})));
  const toggle = (next: Panel) => setPanel(panel === next ? null : next);
  const shoot = (at?: number, anyway = false) => {
    setLater(at);
    void send(anyway, at);
  };

  return (
    <div className="compose">
      <div className="toolbar">
        <Button kind="main" keys="Ctrl+Enter" disabled={busy} onClick={() => shoot()}>{t("send")}</Button>
        <Button active={panel === "later"} onClick={() => toggle("later")}>{t("sendLater")}</Button>
        <Button onClick={() => void addFiles("files/choose")}>{t("attachFiles")}</Button>
        <Button active={panel === "options"} onClick={() => toggle("options")}>{t("moreOptions")}</Button>
        <Button active={panel === "merge"} onClick={() => toggle("merge")}>{t("sendEach")}</Button>
        <Button active={panel === "template"} onClick={() => toggle("template")}>{t("keepTemplate")}</Button>
        <Button keys="Ctrl+S" onClick={() => void saveNow()}>{t("saveDraft")}</Button>
        <Button kind="hot" onClick={() => (sure ? void throwAway(draft.id) : setSure(true))}>{t(sure ? "sureRemove" : "discard")}</Button>
        <Button keys="Esc" onClick={() => setView("mail")}>{t("back")}</Button>
      </div>
      {panel && panel !== "from" && (
        <div className="format format-panel">
          {panel === "later" && <Later onPick={(at) => shoot(at)} />}
          {panel === "options" && <Options draft={draft} />}
          {panel === "merge" && <MergePanel draft={draft} />}
          {panel === "template" && <Template onDone={() => setPanel(null)} />}
        </div>
      )}
      <Security content={content} />
      {problem && <div className="notice notice-hot"><span className="notice-text">{t(problem)}</span></div>}
      {warnings.length > 0 && (
        <div className="notice notice-hot">
          <span className="notice-text">{warnings.map((warning) => t(warning)).join(" ")}</span>
          <Button kind="hot" disabled={busy} onClick={() => shoot(later, true)}>{t("sendAnyway")}</Button>
        </div>
      )}
      {draft.imagesLeftOut && content.answers !== undefined && (
        <div className="notice">
          <span className="notice-text">{t("imagesLeftOut")}</span>
          {content.how === "forward" && <Button onClick={() => forwardAsFile(content.answers)}>{t("forwardFile")}</Button>}
        </div>
      )}
      <div className="compose-head">
        <div className="compose-row">
          <span className="compose-label">{t("fromLabel")}</span>
          <div className="people">
            {panel === "from" ? (
              senders.map(({account, from}) => (
                <Button key={`${account.id} ${from.address}`} active={from.address === content.from.address && account.id === content.account} onClick={() => {
                  setSender(account, from);
                  setPanel(null);
                }}>{from.address}</Button>
              ))
            ) : (
              <button className="person" disabled={senders.length < 2} onClick={() => toggle("from")}>
                <span>{content.from.name ? `${content.from.name} <${content.from.address}>` : content.from.address}</span>
              </button>
            )}
          </div>
          {!more && <Button onClick={() => setMore(true)}>{`${t("cc")} / ${t("bcc")}`}</Button>}
        </div>
        <Recipients label={t("to")} people={content.to} autoFocus={content.to.length === 0} onChange={(to) => change({to})} />
        {more && <Recipients label={t("cc")} people={content.cc} onChange={(cc) => change({cc})} />}
        {more && <Recipients label={t("bcc")} people={content.bcc} onChange={(bcc) => change({bcc})} />}
        <div className="compose-row">
          <span className="compose-label">{t("subject")}</span>
          <input className="compose-subject" value={content.subject} onChange={(event) => change({subject: event.target.value ?? ""})} />
        </div>
        {files.length > 0 && (
          <div className="attachments">
            {files.map((file) => (
              <div key={file.id} className="attachment">
                <Icon name="clip" />
                <span className="attachment-name">{file.name}</span>
                <span className="attachment-size">{fileSize(file.size)}</span>
                <button className="attachment-action" onClick={() => void removeFile(file.id)}><span>{t("removeYes")}</span></button>
              </div>
            ))}
          </div>
        )}
      </div>
      {!content.plain && <FormatBar />}
      <div className="editor-frame" ref={editor} />
    </div>
  );
}

export default function ComposeView({webViewOk}: {webViewOk: boolean}) {
  const t = useText();
  const draft = useCompose((state) => state.draft);
  useEffect(() => () => void leave(), []);

  if (!webViewOk) return <div className="compose"><div className="notice notice-hot"><span className="notice-text">{t("editorFailed")}</span></div></div>;

  return draft ? <Compose key={draft.id} draft={draft} /> : <div className="compose" />;
}
