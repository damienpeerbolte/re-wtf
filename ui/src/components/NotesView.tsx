import {useEffect, useRef, useState} from "react";
import {COLORS} from "../colors";
import {shortDate} from "../i18n";
import {openMenu} from "../menu";
import {listOf, removeItem, saveItem} from "../organizer";
import {noteCard} from "../projects";
import {setDialog, setPending, showFailure, showToast, useStore} from "../store";
import type {Color, Note} from "../types";
import {useText} from "../useText";
import Button from "./Button";

const SAVE_MS = 700;

function Editor({id, note, onGone}: {id: number; note: Note; onGone: () => void}) {
  const t = useText();
  const [data, setData] = useState(note);
  const [sure, setSure] = useState(false);
  const waiting = useRef<{timer: ReturnType<typeof setTimeout>; save: () => void} | null>(null);
  const change = (next: Partial<Note>) => {
    const changed = {...data, ...next, updated: Date.now()};
    setData(changed);
    if (waiting.current) clearTimeout(waiting.current.timer);
    const save = () => {
      waiting.current = null;
      void saveItem("note", changed, id).catch(showFailure);
    };
    waiting.current = {timer: setTimeout(save, SAVE_MS), save};
  };
  const drop = () => {
    if (!waiting.current) return;
    clearTimeout(waiting.current.timer);
    waiting.current = null;
  };

  // What was typed last is kept when you go somewhere else.
  useEffect(() => () => {
    const last = waiting.current;
    if (!last) return;
    clearTimeout(last.timer);
    last.save();
  }, []);

  return (
    <div className="note-editor">
      <div className="toolbar">
        {(Object.keys(COLORS) as Color[]).map((color) => (
          <button key={color} className={`note-color${data.color === color ? " active" : ""}`} style={{backgroundColor: COLORS[color]}} onClick={() => change({color})} />
        ))}
        <Button kind="hot" onClick={() => {
          if (!sure) return setSure(true);
          drop();
          onGone();
          void removeItem(id);
        }}>{t(sure ? "sureRemove" : "removeNote")}</Button>
      </div>
      <textarea className="field-input note-text" autoFocus value={data.text} placeholder={t("noteHint")} onChange={(event) => change({text: event.target.value ?? ""})} />
    </div>
  );
}

export default function NotesView() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const lists = useStore((state) => state.lists);
  const pending = useStore((state) => state.pending);
  const [open, setOpen] = useState<number | null>(null);
  const notes = [...listOf(lists, "note")].sort((a, b) => b.data.updated - a.data.updated);
  const shown = notes.find(({id}) => id === open);
  useEffect(() => {
    if (pending?.noteId === undefined) return;
    setPending(null);
    if (notes.some(({id}) => id === pending.noteId)) setOpen(pending.noteId);
    else showToast("cardGone");
  }, [pending]);
  const add = () => {
    void saveItem("note", {text: "", color: "teal", updated: Date.now()}).then(setOpen, showFailure);
  };

  return (
    <div className="notes">
      <div className="notes-list">
        <div className="toolbar"><Button kind="main" onClick={add}>{t("newNote")}</Button></div>
        <div className="notes-scroll">
          {notes.map(({id, data}) => (
            <button key={id} className={`note${id === open ? " active" : ""}`} style={{borderLeftColor: COLORS[data.color]}} onClick={() => setOpen(id)} onContextMenu={(event) => openMenu(event, [
              {text: "open", run: () => setOpen(id)}, {text: "newNote", run: add},
              {text: "addToProject", run: () => setDialog({kind: "project", cards: [noteCard(id, data)]})},
              // The open note may still have words that are not saved yet; its own button handles that.
              id !== open && "line", id !== open && {text: "removeNote", hot: true, sure: true, run: () => void removeItem(id).catch(showFailure)},
            ])}>
              <span className="note-title">{data.text.trim().split("\n")[0].slice(0, 80) || t("emptyNote")}</span>
              <span className="note-date">{shortDate(data.updated, lang)}</span>
            </button>
          ))}
          {notes.length === 0 && <span className="empty-text">{t("noNotes")}</span>}
        </div>
      </div>
      {shown ? (
        <Editor key={shown.id} id={shown.id} note={shown.data} onGone={() => setOpen(null)} />
      ) : (
        <div className="reader reader-empty"><span className="empty-text">{t("pickNote")}</span></div>
      )}
    </div>
  );
}
