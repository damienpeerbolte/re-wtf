import {useEffect} from "react";
import {setMenuHole} from "../mailWindow";
import {choose, closeMenu, useMenu, type OpenMenu} from "../menu";
import {useNodeRect} from "../useNodeRect";
import {useText} from "../useText";

const WIDTH = 270;
const ROW = 28;
const LINE = 9;
const FRAME = 12; // border and padding
const EDGE = 6;

// Opens to the other side of the pointer where the window ends.
const fit = (at: number, size: number, room: number) => Math.max(EDGE, at + size + EDGE <= room ? at : at - size >= EDGE ? at - size : room - size - EDGE);

function Panel({menu}: {menu: OpenMenu}) {
  const t = useText();
  const box = useNodeRect(setMenuHole);
  const full = menu.entries.reduce((sum, entry) => sum + (entry === "line" ? LINE : ROW), FRAME);
  const height = Math.min(full, window.innerHeight - 2 * EDGE);

  useEffect(() => {
    window.addEventListener("resize", closeMenu);

    return () => window.removeEventListener("resize", closeMenu);
  }, []);

  return (
    <div className="menu" ref={box} style={{left: fit(menu.x, WIDTH, window.innerWidth), top: fit(menu.y, height, window.innerHeight), width: WIDTH, height}}>
      {menu.entries.map((entry, index) => entry === "line" ? <div key={index} className="menu-line" /> : (
        <div key={index} className={`menu-item${index === menu.active ? " active" : ""}${entry.hot ? " hot" : ""}${entry.disabled ? " off" : ""}`} onClick={() => choose(index)}>
          <span className="menu-label">{menu.armed === index ? t("menuSure") : entry.label ?? t(entry.text)}</span>
          {entry.keys && <span className="menu-keys">{entry.keys}</span>}
        </div>
      ))}
    </div>
  );
}

export default function Menu() {
  const menu = useMenu();
  if (!menu) return null;

  return (
    <div className="palette-away" onContextMenu={(event) => {
      event.stopPropagation();
      closeMenu();
    }}>
      <div className="palette-away" onClick={closeMenu} />
      <Panel key={menu.id} menu={menu} />
    </div>
  );
}
