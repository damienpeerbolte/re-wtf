import {useText} from "../useText";
import {setPanic} from "../store";

export default function Panic() {
  const t = useText();

  return (
    <div className="panic" onClick={() => setPanic(false)}>
      <span className="panic-title">{t("panicTitle")}</span>
      <span className="panic-hint">{t("panicHint")}</span>
    </div>
  );
}
