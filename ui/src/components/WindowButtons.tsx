import {useBridgeEvent} from "@getcreact/creact";
import {useState} from "react";
import type {AppEvent} from "../bridge";
import {useText} from "../useText";
import {close, minimize, setButtons, setMaximize, toggleMaximize} from "../titleBar";
import {useNodeRect} from "../useNodeRect";
import Icon from "./Icon";

// Drawn above everything else, so the window can always be closed or moved out of the way.
export default function WindowButtons() {
  const t = useText();
  const [maximized, setMaximized] = useState(false);
  const all = useNodeRect(setButtons);
  const middle = useNodeRect(setMaximize);

  useBridgeEvent<AppEvent>((event) => {
    if (event.type === "window/state") setMaximized(event.maximized);
  });

  return (
    <div className="window-buttons" ref={all}>
      <button className="window-button" aria-label={t("minimize")} onClick={minimize}><Icon name="minimize" /></button>
      <button className="window-button" aria-label={t(maximized ? "restore" : "maximize")} ref={middle} onClick={toggleMaximize}>
        <Icon name={maximized ? "restore" : "maximize"} />
      </button>
      <button className="window-button window-close" aria-label={t("close")} onClick={close}><Icon name="close" /></button>
    </div>
  );
}
