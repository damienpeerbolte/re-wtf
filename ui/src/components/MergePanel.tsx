import {useState} from "react";
import {MERGE_MAX, sendEach, useCompose, type Draft, type MergeStop} from "../compose";
import {ask} from "../host";
import {everyone, readSheet, type Sheet} from "../merge";
import {showFailure} from "../store";
import {useText} from "../useText";
import Button from "./Button";

export default function MergePanel({draft: {content}}: {draft: Draft}) {
  const t = useText();
  const busy = useCompose((state) => state.busy);
  const [sheet, setSheet] = useState<Sheet | null>(null);
  const [unusable, setUnusable] = useState(false);
  const [sure, setSure] = useState(false);
  const [stop, setStop] = useState<MergeStop | null>(null);
  const people = sheet?.people ?? everyone([...content.to, ...content.cc, ...content.bcc]);
  const fields = sheet?.fields ?? ["name", "first", "email"];
  const tooMany = people.length > MERGE_MAX;
  const pick = async () => {
    try {
      const file = await ask("files/text", undefined);
      if (!file.name) return;
      const read = readSheet(file.name, file.text);
      setUnusable(!read);
      setSheet(read);
      setSure(false);
      setStop(null);
    } catch (error) {
      showFailure(error);
    }
  };
  const go = async () => {
    if (!sure) return setSure(true);
    setStop(await sendEach(people, stop !== null && stop.unknown.length === 0));
  };

  return (
    <div className="merge">
      <span className="merge-hint">{t("mergeHint")}</span>
      <span className="merge-hint">{`${t("mergeFields")} ${fields.map((field) => `{{${field}}}`).join("  ")}`}</span>
      {sheet && <span className="merge-hint">{`${sheet.name}: ${sheet.people.length}${sheet.skipped > 0 ? ` (${sheet.skipped} ${t("mergeSkipped")})` : ""}`}</span>}
      {unusable && <span className="merge-stop">{t("mergeNoColumn")}</span>}
      {tooMany && <span className="merge-stop">{`${t("mergeTooMany")} ${MERGE_MAX}`}</span>}
      {stop && stop.unknown.length > 0 && <span className="merge-stop">{`${t("mergeUnknown")} ${stop.unknown.map((name) => `{{${name}}}`).join(" ")}`}</span>}
      {stop && stop.warnings.length > 0 && <span className="merge-stop">{stop.warnings.map((warning) => t(warning)).join(" ")}</span>}
      <div className="merge-actions">
        <Button onClick={() => void pick()}>{t("mergeFile")}</Button>
        {sheet && <Button onClick={() => {
          setSheet(null);
          setSure(false);
          setStop(null);
        }}>{t("mergeNoFile")}</Button>}
        <Button kind={sure ? "hot" : "main"} disabled={busy || people.length === 0 || tooMany} onClick={() => void go()}>
          {`${t(sure ? "mergeSure" : "mergeSend")} (${people.length})`}
        </Button>
      </div>
    </div>
  );
}
