// The mail body and the editor are separate Windows windows (WebView2) that always lie on top of the UI.
// This module tells the host where they go and which parts must stay free for UI on top of them.
import type {AppCommand, Rect} from "./bridge";

type Name = "mail" | "editor";

let send: (command: AppCommand) => void = () => {};
const areas: Record<Name, Rect | null> = {mail: null, editor: null};
let hole: Rect | null = null;
let menuHole: Rect | null = null;
let hidden = false;
let content: AppCommand | null = null;

const EMPTY: Rect = {x: 0, y: 0, width: 0, height: 0};

const place = (name: Name) =>
  send({type: `${name}/place`, area: areas[name] ?? EMPTY, holes: [hole, menuHole].filter((one) => one !== null), visible: areas[name] !== null && !hidden});

const placeAll = () => {
  place("mail");
  place("editor");
};

export function connect(dispatch: (command: AppCommand) => void): void {
  send = dispatch;
  resend();
}

export const dispatch = (command: AppCommand) => send(command);

// The host drops messages until WebView2 has started, so everything is sent again then.
export function resend(): void {
  if (content) send(content);
  placeAll();
}

// askLinks: a clicked link comes back as "mail/link" instead of opening at once.
export function showMail(html: string, allowImages: boolean, askLinks: boolean): void {
  content = {type: "mail/show", html, allowImages, askLinks};
  send(content);
}

export function setArea(next: Rect | null): void {
  areas.mail = next;
  place("mail");
}

export function setEditorArea(next: Rect | null): void {
  areas.editor = next;
  place("editor");
}

export function setHole(next: Rect | null): void {
  hole = next;
  placeAll();
}

export function setMenuHole(next: Rect | null): void {
  menuHole = next;
  placeAll();
}

export function setHidden(next: boolean): void {
  hidden = next;
  placeAll();
}
