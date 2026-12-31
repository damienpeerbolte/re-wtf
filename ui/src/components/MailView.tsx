import type {CrPointerEvent} from "@getcreact/creact";
import {useRef} from "react";
import {changeSettings, step, stopZero, useStore} from "../store";
import {useText} from "../useText";
import Button from "./Button";
import MessageList from "./MessageList";
import Reader from "./Reader";
import Toolbar from "./Toolbar";

const MIN_LIST = {right: 300, bottom: 180};
const MIN_READER = {right: 320, bottom: 220};
const TREE_WIDTH = 234;
const BARS_HEIGHT = 112; // top bar and toolbar

const clamp = (value: number, min: number, max: number) => Math.max(min, Math.min(max, value));

function Splitter({pane}: {pane: "right" | "bottom"}) {
  const start = useRef<{pointer: number; size: number} | null>(null);
  const size = useStore(({settings}) => (pane === "right" ? settings.listWidth : settings.listHeight));
  const position = (event: CrPointerEvent) => (pane === "right" ? event.clientX : event.clientY);

  const onPointerDown = (event: CrPointerEvent) => {
    event.currentTarget.setPointerCapture(event.pointerId);
    start.current = {pointer: position(event), size};
  };
  const onPointerMove = (event: CrPointerEvent) => {
    if (!start.current) return;
    const room = pane === "right" ? window.innerWidth - TREE_WIDTH : window.innerHeight - BARS_HEIGHT;
    const wanted = start.current.size + position(event) - start.current.pointer;
    const next = Math.round(clamp(wanted, MIN_LIST[pane], room - MIN_READER[pane]));
    changeSettings(pane === "right" ? {listWidth: next} : {listHeight: next});
  };
  const stop = () => {
    start.current = null;
  };

  return (
    <div
      className={`splitter splitter-${pane}`}
      onPointerDown={onPointerDown}
      onPointerMove={onPointerMove}
      onPointerUp={stop}
      onPointerCancel={stop}
    />
  );
}

// One mail at a time until the inbox is empty.
function Zero({webViewOk}: {webViewOk: boolean}) {
  const t = useText();
  const left = useStore((state) => state.rows.length);

  return (
    <div className="mail">
      <Toolbar />
      <div className="notice">
        <span className="notice-text">{left > 0 ? `${left} ${t("toGo")}` : t("zeroDone")}</span>
        {left > 0 && <Button onClick={() => step(1)}>{t("skip")}</Button>}
        <Button keys="Esc" onClick={stopZero}>{t("stop")}</Button>
      </div>
      <div className="panes"><Reader webViewOk={webViewOk} /></div>
    </div>
  );
}

export default function MailView({webViewOk}: {webViewOk: boolean}) {
  const {pane, listWidth, listHeight} = useStore((state) => state.settings);
  const zero = useStore((state) => state.zero);
  const reading = useStore((state) => state.reading);

  if (zero) return <Zero webViewOk={webViewOk} />;
  if (pane === "off") {
    return (
      <div className="mail">
        <Toolbar />
        <div className="panes">{reading ? <Reader webViewOk={webViewOk} /> : <div className="list-box grow"><MessageList /></div>}</div>
      </div>
    );
  }

  return (
    <div className="mail">
      <Toolbar />
      <div className={`panes panes-${pane}`}>
        <div className="list-box" style={pane === "right" ? {width: listWidth} : {height: listHeight}}><MessageList /></div>
        <Splitter pane={pane} />
        <Reader webViewOk={webViewOk} />
      </div>
    </div>
  );
}
