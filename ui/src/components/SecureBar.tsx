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

// Who signed the mail, and whether that can be believed.
export default function SecureBar({mail, inside}: {mail: number; inside: SecureBody}) {
  const t = useText();
  const {encrypted, signer} = inside;
  const [kept, setKept] = useState(signer?.known ?? true);
  const bad = signer !== null && signer.status !== "good";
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
        ].join(" ")}
      </span>
      {signer?.status === "good" && !kept && <Button onClick={() => void keep()}>{t("keepCertificate")}</Button>}
    </div>
  );
}
