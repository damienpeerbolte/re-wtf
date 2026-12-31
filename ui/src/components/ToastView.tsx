import {useEffect} from "react";
import {useText} from "../useText";
import {hideToast, undo, useStore} from "../store";
import Button from "./Button";

const VISIBLE_MS = 6000;

// Sits over the folder tree: the mail window would cover it anywhere else.
export default function ToastView() {
  const t = useText();
  const toast = useStore((state) => state.toast);

  useEffect(() => {
    if (!toast) return;
    const timer = setTimeout(() => hideToast(toast.id), toast.action?.ms ?? VISIBLE_MS);

    return () => clearTimeout(timer);
  }, [toast]);

  if (!toast) return null;

  return (
    <div key={toast.id} className="toast">
      <span className="toast-text">{t(toast.text)}</span>
      {toast.detail && <span className="toast-detail">{toast.detail}</span>}
      {toast.action && (
        <Button kind="main" onClick={() => {
          hideToast(toast.id);
          toast.action!.run();
        }}>{t(toast.action.text)}</Button>
      )}
      {toast.canUndo && <Button onClick={undo}>{t("doUndo")}</Button>}
    </div>
  );
}
