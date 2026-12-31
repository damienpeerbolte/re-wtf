import {useMemo} from "react";
import {htmlToText} from "../compose";
import {formatCount} from "../i18n";
import {useStore} from "../store";
import type {Mail, MailBody, MailHeader} from "../types";
import {useText} from "../useText";
import {verdictOf, wtf, WTF_LOUD} from "../wtf";

const MAX_REASONS = 4;
const TRACK = 120; // pixels

export default function WtfMeter({mail, body, header}: {mail: Mail; body: MailBody; header: MailHeader | null}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const {score, reasons} = useMemo(() => wtf({
    subject: mail.subject,
    text: body.text || htmlToText(body.html),
    people: header ? header.to.length + header.cc.length : 0,
    files: body.attachments.map((file) => file.name),
  }), [mail.subject, body, header]);

  return (
    <div className={`wtf${score >= WTF_LOUD ? " wtf-loud" : ""}`}>
      <span className="wtf-name">{t("wtfName")}</span>
      <div className="wtf-track" style={{width: TRACK}}><div className="wtf-fill" style={{width: Math.round((score / 100) * TRACK)}} /></div>
      <span className="wtf-score">{String(score)}</span>
      <span className="wtf-verdict">{t(verdictOf(score))}</span>
      <span className="wtf-reasons">
        {reasons.slice(0, MAX_REASONS).map((reason) => (reason.count > 0 ? `${t(reason.text)}: ${formatCount(reason.count, lang)}` : t(reason.text))).join("  /  ")}
      </span>
    </div>
  );
}
