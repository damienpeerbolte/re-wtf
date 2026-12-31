import {useState} from "react";
import {insert, useCompose} from "../compose";
import {runEditor} from "../editor";
import {type TextKey} from "../i18n";
import {useText} from "../useText";
import {useStore} from "../store";
import Button from "./Button";

type Panel = "font" | "size" | "color" | "mark" | "list" | "align" | "link" | "table" | "insert";

const FONTS = ["Segoe UI", "Arial", "Calibri", "Georgia", "Times New Roman", "Verdana", "Courier New"];
const SIZES = [8, 10, 11, 12, 14, 18, 24, 36];
const COLORS = ["#000000", "#5f6368", "#c5221f", "#e8710a", "#188038", "#1967d2", "#8430ce", "#d01884", "#ffffff"];
const MARKS = ["transparent", "#fff475", "#ccff90", "#a7ffeb", "#cbf0f8", "#fdcfe8", "#fbbc04"];
const PANELS: [Panel, TextKey][] = [
  ["font", "formatFont"], ["size", "formatSize"], ["color", "formatColor"], ["mark", "formatMark"], ["list", "formatList"],
  ["align", "formatAlign"], ["link", "formatLink"], ["table", "formatTable"], ["insert", "insertText"],
];

const run = (name: string, value?: string) => runEditor({type: "run", name, value});

function Swatches({colors, onPick}: {colors: string[]; onPick: (color: string) => void}) {
  return (
    <>
      {colors.map((color) => (
        <button key={color} className="swatch" style={{backgroundColor: color === "transparent" ? "#ffffff" : color}} onClick={() => onPick(color)}>
          <span className="swatch-none">{color === "transparent" ? "×" : ""}</span>
        </button>
      ))}
    </>
  );
}

function LinkPanel({link, onDone}: {link: string; onDone: () => void}) {
  const t = useText();
  const [value, setValue] = useState(link);
  const apply = () => {
    const url = value.trim();
    if (url) runEditor({type: "link", value: /^[a-z][a-z0-9+.-]*:/i.test(url) ? url : `https://${url}`});
    onDone();
  };

  return (
    <>
      <input className="field-input format-input" value={value} placeholder="https://" onChange={(event) => setValue(event.target.value ?? "")} onKeyDown={(event) => event.key === "Enter" && apply()} />
      <Button kind="main" onClick={apply}>{t("apply")}</Button>
      {link !== "" && <Button onClick={() => (run("unlink"), onDone())}>{t("removeLink")}</Button>}
    </>
  );
}

function TablePanel({inside}: {inside: boolean}) {
  const t = useText();
  const [rows, setRows] = useState(2);
  const [columns, setColumns] = useState(3);
  if (inside) {
    return (["addRow", "addColumn", "dropRow", "dropColumn", "dropTable"] as const).map((name) => (
      <Button key={name} onClick={() => runEditor({type: "editTable", name})}>{t(name)}</Button>
    ));
  }
  const counter = (label: string, value: number, change: (value: number) => void) => (
    <>
      <span className="format-label">{`${label}: ${value}`}</span>
      <Button onClick={() => change(Math.max(1, value - 1))}>−</Button>
      <Button onClick={() => change(Math.min(20, value + 1))}>+</Button>
    </>
  );

  return (
    <>
      {counter(t("rows"), rows, setRows)}
      {counter(t("columns"), columns, setColumns)}
      <Button kind="main" onClick={() => runEditor({type: "table", rows, columns})}>{t("insertText")}</Button>
    </>
  );
}

export default function FormatBar({snippets = true}: {snippets?: boolean}) {
  const t = useText();
  const format = useCompose((state) => state.format);
  const all = useStore((state) => state.snippets);
  const [panel, setPanel] = useState<Panel | null>(null);
  const close = () => setPanel(null);
  const texts = all.filter((snippet) => snippet.kind !== "signature");
  const pick = (name: string, value?: string) => {
    run(name, value);
    close();
  };

  return (
    <>
      <div className="format">
        <Button active={format?.bold} onClick={() => run("bold")}>B</Button>
        <Button active={format?.italic} onClick={() => run("italic")}>I</Button>
        <Button active={format?.underline} onClick={() => run("underline")}>U</Button>
        <Button active={format?.strike} onClick={() => run("strikeThrough")}>S</Button>
        {PANELS.filter(([name]) => snippets || name !== "insert").map(([name, text]) => (
          <Button key={name} active={panel === name} onClick={() => setPanel(panel === name ? null : name)}>{t(text)}</Button>
        ))}
        <Button onClick={() => run("removeFormat")}>{t("formatClear")}</Button>
      </div>
      {panel && (
        <div className="format format-panel">
          {panel === "font" && FONTS.map((font) => <Button key={font} active={format?.font === font} onClick={() => pick("fontName", font)}>{font}</Button>)}
          {panel === "size" && SIZES.map((size) => (
            <Button key={size} active={Number.parseFloat(String(format?.size)) === size} onClick={() => (runEditor({type: "size", value: size}), close())}>{String(size)}</Button>
          ))}
          {panel === "color" && <Swatches colors={COLORS} onPick={(color) => pick("foreColor", color)} />}
          {panel === "mark" && <Swatches colors={MARKS} onPick={(color) => pick("hiliteColor", color)} />}
          {panel === "list" && (
            <>
              <Button active={format?.bullets} onClick={() => run("insertUnorderedList")}>{t("bulletList")}</Button>
              <Button active={format?.numbers} onClick={() => run("insertOrderedList")}>{t("numberList")}</Button>
              <Button onClick={() => run("indent")}>{t("indent")}</Button>
              <Button onClick={() => run("outdent")}>{t("outdent")}</Button>
            </>
          )}
          {panel === "align" && (
            <>
              <Button onClick={() => pick("justifyLeft")}>{t("alignLeft")}</Button>
              <Button onClick={() => pick("justifyCenter")}>{t("alignCenter")}</Button>
              <Button onClick={() => pick("justifyRight")}>{t("alignRight")}</Button>
            </>
          )}
          {panel === "link" && <LinkPanel link={format?.link ?? ""} onDone={close} />}
          {panel === "table" && <TablePanel inside={format?.table ?? false} />}
          {panel === "insert" && texts.length === 0 && <span className="format-label">{t("noSnippets")}</span>}
          {panel === "insert" && texts.map((snippet) => <Button key={snippet.id} onClick={() => (insert(snippet), close())}>{snippet.name}</Button>)}
        </div>
      )}
    </>
  );
}
