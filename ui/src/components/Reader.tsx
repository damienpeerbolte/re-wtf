import {useBridgeEvent} from "@getcreact/creact";
import {useEffect, useMemo, useState} from "react";
import {useApp, type AppEvent} from "../bridge";
import {answer, editMail, htmlToText} from "../compose";
import {isOutside, isFirstMail} from "../outside";
import {ask, failureOf} from "../host";
import {errorKey, formatCount, longDate, shortDate, type TextKey} from "../i18n";
import {useText} from "../useText";
import {mailHtml} from "../mailHtml";
import {dispatch, setArea, showMail} from "../mailWindow";
import {openMenu} from "../menu";
import {webMenu} from "../menus";
import {fileSize, titleOf} from "../names";
import {conversation, getMail, hasMail} from "../mailbox";
import {allowImages, setDialog, show, showFailure, showToast, targets, useMail, useStore} from "../store";
import {fileCard} from "../projects";
import {readAloud, stopReading, useReading} from "../speech";
import type {Attachment, Failure, Mail, MailBody, MailHeader, SecureBody} from "../types";
import {useNodeRect} from "../useNodeRect";
import Button from "./Button";
import InvitationBar from "./InvitationBar";
import Icon from "./Icon";
import Labels from "./Labels";
import SecureBar from "./SecureBar";
import Votes from "./Votes";
import WtfMeter from "./WtfMeter";

const SIGNALS: Record<string, TextKey> = {auth: "sigAuth", name: "sigName", reply: "sigReply"};

const warningsOf = (mail: Mail, body: MailBody | null): TextKey[] => [
  ...mail.signals.split(" ").filter((signal) => signal in SIGNALS).map((signal) => SIGNALS[signal]),
  ...(body?.misleadingLink ? (["sigLink"] as const) : []),
];

const SENSITIVITY: Record<string, TextKey> = {personal: "forPersonal", private: "forPrivate", "company-confidential": "forConfidential"};

// Sealed: it came encrypted, so nothing is fetched from outside. That is how the text could leak away.
function Body({mail, body, suspicious, sealed}: {mail: Mail; body: MailBody; suspicious: boolean; sealed: boolean}) {
  const t = useText();
  const bridge = useApp();
  const theme = useStore((state) => state.settings.theme);
  // A forged sender must not profit from the trust you gave the real one.
  const trusted = useStore((state) => state.imageSenders.has(mail.address)) && !suspicious;
  const [showImages, setShowImages] = useState(false);
  const [blocked, setBlocked] = useState(0);
  const [link, setLink] = useState<string | null>(null);
  const html = mailHtml(body, theme);
  const allowed = !sealed && (showImages || trusted);
  const box = useNodeRect(setArea);

  useEffect(() => {
    setBlocked(0);
    showMail(html, allowed, suspicious);
  }, [html, allowed, suspicious]);

  useBridgeEvent<AppEvent>((event) => {
    if (event.type === "mail/blockedImages") setBlocked(event.count);
    if (event.type === "mail/link") setLink(event.url);
    if (event.type === "mail/menu") webMenu(event, setLink); // shows where it goes first
  });

  return (
    <>
      {link !== null && (
        <div className="notice notice-hot">
          <span className="notice-text">{`${t("linkGoesTo")} ${link.length > 300 ? `${link.slice(0, 300)}…` : link}`}</span>
          <Button onClick={() => setLink(null)}>{t("dropLink")}</Button>
          <Button
            kind="hot"
            onClick={() => {
              bridge.dispatch({type: "link/open", url: link});
              setLink(null);
            }}
          >
            {t("openLink")}
          </Button>
        </div>
      )}
      {blocked > 0 && (
        <div className="notice">
          <span className="notice-text">{`${blocked} ${t(blocked === 1 ? "blockedOne" : "blockedMany")}`}</span>
          {!sealed && <Button onClick={() => setShowImages(true)}>{t("showImages")}</Button>}
          {!suspicious && !sealed && mail.address !== "" && <Button onClick={() => void allowImages(mail.address)}>{t("alwaysImages")}</Button>}
        </div>
      )}
      <div className="mail-frame" ref={box} />
    </>
  );
}

function AttachmentItem({file, mail}: {file: Attachment; mail: number}) {
  const t = useText();
  const [busy, setBusy] = useState(false);
  const run = (work: Promise<unknown>) => {
    setBusy(true);
    work.catch(showFailure).finally(() => setBusy(false));
  };

  return (
    <div className="attachment" onContextMenu={(event) => openMenu(event, [
      {text: "openFile", disabled: busy, run: () => run(ask("attachment/open", {id: file.id}))},
      {text: "saveFile", disabled: busy, run: () => run(ask("attachment/save", {id: file.id}).then(({name}) => showToast("savedFile", name)))},
      {text: "addToProject", run: () => setDialog({kind: "project", cards: [fileCard(file, getMail(mail))]})},
    ])}>
      <Icon name="clip" />
      <span className="attachment-name">{file.name}</span>
      <span className="attachment-size">{fileSize(file.size)}</span>
      <button className="attachment-action" disabled={busy} onClick={() => run(ask("attachment/open", {id: file.id}))}>
        <span>{t("openFile")}</span>
      </button>
      <button
        className="attachment-action"
        disabled={busy}
        onClick={() => run(ask("attachment/save", {id: file.id}).then(({name}) => showToast("savedFile", name)))}
      >
        <span>{t("saveFile")}</span>
      </button>
    </div>
  );
}

// The other mail of the conversation, also what is in another folder, such as your own answers.
function Conversation({id}: {id: number}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const revision = useStore((state) => state.revision);
  const ids = useMemo(() => (hasMail(id) ? conversation(id) : []), [id, revision]);
  if (ids.length < 2) return null;

  return (
    <div className="thread">
      {ids.map((other) => {
        const mail = getMail(other);

        return (
          <button key={other} className={`thread-mail${other === id ? " active" : ""}${mail.unread ? " unread" : ""}`} onClick={() => show(other)}>
            <span className="thread-from">{mail.from || mail.address || t("noSender")}</span>
            <span className="thread-text">{mail.preview}</span>
            <span className="thread-note">{`${titleOf(mail.folder, t)}  ${shortDate(mail.date, lang)}`}</span>
          </button>
        );
      })}
    </div>
  );
}

function Unsubscribe({mail, header}: {mail: Mail; header: MailHeader}) {
  const t = useText();
  const [busy, setBusy] = useState(false);
  const stop = async () => {
    if (!header.oneClick) return dispatch({type: "link/open", url: header.unsubscribe});
    setBusy(true);
    try {
      await ask("mail/unsubscribe", {id: mail.id});
      showToast("unsubscribed", mail.from || mail.address);
    } catch (error) {
      showFailure(error);
      setBusy(false);
    }
  };

  return (
    <div className="notice">
      <span className="notice-text">{t("isNewsletter")}</span>
      <Button disabled={busy} onClick={() => void stop()}>{t(header.oneClick ? "unsubscribe" : "unsubscribePage")}</Button>
    </div>
  );
}

function Message({id, webViewOk}: {id: number; webViewOk: boolean}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const mail = useMail(id);
  const draft = useStore((state) => state.folders.some((folder) => folder.id === mail.folder && folder.kind === "drafts"));
  const [outer, setBody] = useState<MailBody | null>(null);
  const [inside, setInside] = useState<SecureBody | null>(null);
  const reading = useReading() === id;
  const [failure, setFailure] = useState<Failure | null>(null);
  const [attempt, setAttempt] = useState(0);
  const [header, setHeader] = useState<MailHeader | null>(null);
  const theme = useStore((state) => state.settings.theme);
  const meter = useStore((state) => state.settings.wtf);
  const verdict = useStore((state) => state.verdicts.get(mail.address.toLowerCase()));
  const tags: TextKey[] = draft ? [] : [
    ...(verdict ? [verdict] : []),
    ...(isOutside(mail) ? (["external"] as const) : []),
    ...(isFirstMail(mail) ? (["firstMail"] as const) : []),
  ];

  useEffect(() => {
    let stale = false;
    setFailure(null);
    ask("mail/body", {id}).then(
      (loaded) => {
        if (stale) return;
        setBody(loaded);
        if (loaded.secure) ask("mail/secure", {id}).then((found) => !stale && setInside(found), (error) => !stale && setFailure(failureOf(error)));
        ask("mail/header", {id}).then((found) => !stale && setHeader(found), () => undefined);
      },
      (error) => !stale && setFailure(failureOf(error)),
    );

    return () => {
      stale = true;
    };
  }, [id, attempt]);

  useEffect(() => stopReading, [id]);

  // A sealed mail has nothing to show until it is opened.
  const body: MailBody | null = outer?.secure === "wrapped" ? inside && {...outer, ...inside} : outer;
  const sensitivity = header?.sensitivity ? SENSITIVITY[header.sensitivity.toLowerCase()] : undefined;
  const warnings = warningsOf(mail, body);

  return (
    <div className="reader">
      <div className="reader-head">
        <span className="reader-subject">{mail.subject || t("noSubject")}</span>
        <div className="reader-line">
          <span className="reader-from">{mail.from || t("noSender")}</span>
          <span className="reader-address">{mail.address}</span>
          {tags.map((tag) => <span key={tag} className={`tag tag-${tag}`}>{t(tag)}</span>)}
          {header?.sensitivity && <span className="tag">{sensitivity ? t(sensitivity) : header.sensitivity.slice(0, 60)}</span>}
        </div>
        <div className="reader-line">
          <span className="reader-to">{`${t("to")}: ${mail.to}`}</span>
          <span className="reader-date">{longDate(mail.date, lang)}</span>
        </div>
        <div className="reader-actions">
          {draft ? (
            <Button kind="main" onClick={() => void editMail(mail)}>{t("editDraft")}</Button>
          ) : (
            <>
              <Button kind="main" keys="Ctrl+R" onClick={() => void answer("reply", id)}>{t("reply")}</Button>
              <Button onClick={() => void answer("all", id)}>{t("replyAll")}</Button>
              <Button onClick={() => void answer("forward", id)}>{t("forward")}</Button>
              {body && (
                <Button onClick={() => dispatch({type: "mail/window", title: mail.subject || t("noSubject"), html: mailHtml(body, theme), allowImages: false})}>
                  {t("ownWindow")}
                </Button>
              )}
              {body && (
                <Button active={reading} onClick={() => (reading ? stopReading() : void readAloud(id, body.text || htmlToText(body.html)))}>
                  {t(reading ? "stopReading" : "readAloud")}
                </Button>
              )}
              <Button onClick={() => setDialog({kind: "more"})}>{t("more")}</Button>
            </>
          )}
        </div>
        <Labels mails={[id]} />
        {body && body.attachments.length > 0 && (
          <div className="attachments">{body.attachments.map((file) => <AttachmentItem key={file.id} file={file} mail={mail.id} />)}</div>
        )}
      </div>
      {meter && body && !draft && warnings.length === 0 && <WtfMeter mail={mail} body={body} header={header} />}
      <Conversation id={id} />
      {warnings.length > 0 && (
        <div className="warnings">
          <span className="warnings-title">{t("warnTitle")}</span>
          {warnings.map((warning) => <span key={warning}>{t(warning)}</span>)}
        </div>
      )}
      {(body?.invitation || body?.attachments.some((file) => /\.ics$/i.test(file.name))) && <InvitationBar key={id} mail={id} />}
      {header && header.unsubscribe !== "" && warnings.length === 0 && <Unsubscribe mail={mail} header={header} />}
      {inside && <SecureBar key={`secure-${id}`} mail={id} inside={inside} />}
      {header && !draft && header.votes !== "" && <Votes mail={mail} header={header} />}
      {failure && (
        <div className="notice">
          <span className="notice-text">{t(errorKey(failure.code))}</span>
          <Button onClick={() => setAttempt(attempt + 1)}>{t("retry")}</Button>
        </div>
      )}
      {!body && !failure && <div className="loading"><span>{t("loadingMail")}</span></div>}
      {body && webViewOk && <Body mail={mail} body={body} suspicious={warnings.length > 0} sealed={inside?.encrypted === true} />}
      {body && !webViewOk && (
        <div className="plain">
          <div className="notice"><span className="notice-text">{t("viewFailed")}</span></div>
          <span className="plain-text">{body.text}</span>
        </div>
      )}
    </div>
  );
}

export default function Reader({webViewOk}: {webViewOk: boolean}) {
  const t = useText();
  const shown = useStore((state) => state.shown);
  const count = useStore((state) => state.selected.size);
  const lang = useStore((state) => state.settings.lang);

  if (count > 1) {
    return (
      <div className="reader reader-empty">
        <span className="big-count">{formatCount(targets().length, lang)}</span>
        <span className="empty-text">{t("selected")}</span>
      </div>
    );
  }
  if (shown === null) return <div className="reader reader-empty"><span className="empty-text">{t("noMail")}</span></div>;

  return <Message key={shown} id={shown} webViewOk={webViewOk} />;
}
