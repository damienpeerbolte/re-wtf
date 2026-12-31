// The app draws its own title bar. This module tells the host which part of it drags the
// window, and which parts are buttons.
import type {AppCommand, Rect} from "./bridge";

let send: (command: AppCommand) => void = () => {};

const EMPTY: Rect = {x: 0, y: 0, width: 0, height: 0};
const rects = {bar: EMPTY, search: EMPTY, actions: EMPTY, buttons: EMPTY, maximize: EMPTY};

function place(): void {
  const {bar, search, actions, buttons, maximize} = rects;
  send({type: "window/bar", bar, controls: [search, actions, buttons], maximize});
}

const setter = (name: keyof typeof rects) => (rect: Rect | null) => {
  rects[name] = rect ?? EMPTY;
  place();
};

export const setBar = setter("bar");
export const setSearch = setter("search");
export const setActions = setter("actions");
export const setButtons = setter("buttons");
export const setMaximize = setter("maximize");

export function connect(dispatch: (command: AppCommand) => void): void {
  send = dispatch;
  place();
}

export const minimize = () => send({type: "window/minimize"});
export const toggleMaximize = () => send({type: "window/maximize"});
export const close = () => send({type: "window/close"});
