// The text editor: a page in its own window. See host/editor_page.h for its side of the messages.
import type {EditorCommand, EditorEvent, EditorOpen} from "./bridge";
import {dispatch} from "./mailWindow";

export type Written = {html: string; text: string; own: string}; // own: without the quote and the signature

let opened: {id: number; message: EditorOpen; allowImages: boolean} | null = null;
let written: Written | null = null;
let listener: (event: EditorEvent) => void = () => {};
let waiting: (() => void)[] = [];

const REPORT_MS = 1500;

export function openEditor(id: number, message: Omit<EditorOpen, "type">, allowImages: boolean, onEvent: (event: EditorEvent) => void): void {
  opened = {id, message: {type: "open", ...message}, allowImages};
  written = null;
  listener = onEvent;
  dispatch({type: "editor/open", ...opened});
}

export function closeEditor(): void {
  opened = null;
  listener = () => {};
  dispatch({type: "editor/close"});
}

// The window started, perhaps again: what was written so far goes back in.
export function reopenEditor(): void {
  if (!opened) return;
  const message = written ? {...opened.message, html: written.html || opened.message.html, text: written.text} : opened.message;
  dispatch({type: "editor/open", ...opened, message});
}

export const tellEditor = (message: EditorCommand) => dispatch({type: "editor/send", message});

export function runEditor(message: EditorCommand): void {
  tellEditor(message);
  dispatch({type: "editor/focus"});
}

export const focusEditor = () => dispatch({type: "editor/focus"});

export function onEditorMessage(event: EditorEvent): void {
  if (event.type === "change") {
    written = {html: event.html, text: event.text, own: event.own};
    for (const done of waiting.splice(0)) done();
  }
  listener(event);
}

// What is in the editor this moment, also the last half second of typing.
export async function readEditor(): Promise<Written | null> {
  await new Promise<void>((resolve) => {
    const timer = setTimeout(resolve, REPORT_MS);
    waiting.push(() => {
      clearTimeout(timer);
      resolve();
    });
    tellEditor({type: "report"});
  });

  return written;
}
