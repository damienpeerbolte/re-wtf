import {useState} from "react";
import {ask} from "../host";
import type {TextKey} from "../i18n";
import {showFailure, showToast} from "../store";
import type {SecureBody, Signer} from "../types";
import {useText} from "../useText";
import Button from "./Button";

const STATUS: Record<Signer["status"], TextKey> = {
  good: "signedGood", other: "signedOther", untrusted: "signedUntrusted", weak: "signedWeak", changed: "signedChanged",
};

const CHECKED = {valid: "notRevoked", revoked: "isRevoked", unknown: "maybeRevoked"} as const;

// Who signed the mail, and whether that can be believed.
export default function SecureBar({mail, inside}: {mail: number; inside: SecureBody}) {
  const t = useText();
  const {encrypted, signer} = inside;
  const [kept, setKept] = useState(signer?.known ?? true);
  const [state, setState] = useState<"valid" | "revoked" | "unknown" | "busy" | null>(null);
  const bad = signer !== null && (signer.status !== "good" || state === "revoked");
  const check = () => {
    setState("busy");
    ask("secure/check", {id: mail}).then((answer) => setState(answer.state), (error) => {
      setState(null);
      showFailure(error);
    });
  };
  const keep = () => ask("secure/keep", {id: mail}).then(() => {
    setKept(true);
    showToast("certificateKept", signer?.address);
  }, showFailure);

  return (
    <div className={`notice${bad ? " notice-hot" : ""}`}>
      <span className="notice-text">
        {[
          ...(encrypted ? [t("wasEncrypted")] : []),
          signer ? `${t(STATUS[signer.status])} ${signer.name || signer.address} <${signer.address}> · ${signer.issuer}` : t("notSigned"),
          ...(state !== null && state !== "busy" ? [t(CHECKED[state])] : []),
        ].join(" ")}
      </span>
      {signer?.status === "good" && (state === null || state === "busy") && (
        <Button disabled={state === "busy"} onClick={check}>{t(state === "busy" ? "working" : "checkRevoked")}</Button>
      )}
      {signer?.status === "good" && !kept && <Button onClick={() => void keep()}>{t("keepCertificate")}</Button>}
    </div>
  );
}
