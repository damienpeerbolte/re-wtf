import {useText} from "../useText";
import {getState, setPalette, setPanic, setView, useStore} from "../store";
import {setActions, setBar, setSearch} from "../titleBar";
import {useNodeRect} from "../useNodeRect";
import Button from "./Button";
import Logo from "./Logo";

// Also the title bar: the host drags the window by every part that is not a button.
export default function TopBar() {
  const t = useText();
  const view = useStore((state) => state.view);
  const bar = useNodeRect(setBar);
  const search = useNodeRect(setSearch);
  const actions = useNodeRect(setActions);

  return (
    <div className="topbar" ref={bar}>
      <div className="logo"><Logo /></div>
      <button className="search" ref={search} onClick={() => setPalette(!getState().palette)}>
        <span className="search-text">{t("search")}</span>
        <span className="keys">Ctrl+K</span>
      </button>
      <div className="topbar-actions" ref={actions}>
        <Button active={view === "settings"} onClick={() => setView(view === "settings" ? "mail" : "settings")}>
          {t("settings")}
        </Button>
        <Button kind="hot" keys="F12" onClick={() => setPanic(true)}>{t("panic")}</Button>
      </div>
    </div>
  );
}
