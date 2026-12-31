import {changeSettings, defaults, getState, step, stopZero, useStore} from "../store";
import {useText} from "../useText";
import Button from "./Button";
import MessageList from "./MessageList";
import Reader from "./Reader";
import Splitter from "./Splitter";
import Toolbar from "./Toolbar";

const MIN_LIST = {right: 300, bottom: 180};
const MIN_READER = {right: 320, bottom: 220};
const BARS_HEIGHT = 112; // top bar and toolbar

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
        {pane === "right"
          ? <Splitter
              pane="right" size={listWidth} usual={defaults.listWidth} onSize={(size) => changeSettings({listWidth: size})}
              range={() => [MIN_LIST.right, window.innerWidth - getState().settings.treeWidth - MIN_READER.right]}
            />
          : <Splitter
              pane="bottom" size={listHeight} usual={defaults.listHeight} onSize={(size) => changeSettings({listHeight: size})}
              range={() => [MIN_LIST.bottom, window.innerHeight - BARS_HEIGHT - MIN_READER.bottom]}
            />}
        <Reader webViewOk={webViewOk} />
      </div>
    </div>
  );
}
