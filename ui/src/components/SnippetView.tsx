import {changeSnippet, closeSnippet, saveSnippet, useCompose} from "../compose";
import {useText} from "../useText";
import {setEditorArea} from "../mailWindow";
import {useNodeRect} from "../useNodeRect";
import Button from "./Button";
import FormatBar from "./FormatBar";

export default function SnippetView() {
  const t = useText();
  const snippet = useCompose((state) => state.snippet);
  const editor = useNodeRect(setEditorArea);
  if (!snippet) return <div className="compose" ref={editor} />;

  return (
    <div className="compose">
      <div className="toolbar">
        <Button kind="main" disabled={!snippet.name.trim()} onClick={() => void saveSnippet()}>{t("save")}</Button>
        <Button keys="Esc" onClick={closeSnippet}>{t("cancel")}</Button>
      </div>
      <div className="compose-head">
        <div className="compose-row">
          <span className="compose-label">{t("nameLabel")}</span>
          <input className="compose-subject" value={snippet.name} onChange={(event) => changeSnippet({name: event.target.value ?? ""})} />
        </div>
        {snippet.kind === "template" && (
          <div className="compose-row">
            <span className="compose-label">{t("subject")}</span>
            <input className="compose-subject" value={snippet.subject} onChange={(event) => changeSnippet({subject: event.target.value ?? ""})} />
          </div>
        )}
      </div>
      <FormatBar snippets={false} />
      <div className="editor-frame" ref={editor} />
    </div>
  );
}
