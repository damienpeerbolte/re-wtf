import {useEffect, useState} from "react";
import type {ReactNode} from "react";
import {editSnippet, removeSnippet} from "../compose";
import {commands} from "../commands";
import {languages, type Lang, type TextKey} from "../i18n";
import {useText} from "../useText";
import {ask} from "../host";
import {statusText} from "../names";
import {changeSettings, editAccount, raiseAccount, setView, showFailure, useStore, type Settings} from "../store";
import {isZone} from "../dates";
import {exportSettings, importSettings} from "../backup";
import {COUNTRIES} from "../holidays";
import Button from "./Button";
import Select from "./Select";
import Categories from "./Categories";

type Option<T> = readonly [value: T, label: string];

function Choice<K extends keyof Settings>({name, title, options}: {name: K; title: string; options: Option<Settings[K]>[]}) {
  const value = useStore((state) => state.settings[name]);

  return (
    <div className="setting">
      <span className="setting-title">{title}</span>
      <div className="setting-options">
        {options.map(([option, label]) => (
          <Button key={label} active={option === value} onClick={() => changeSettings({[name]: option})}>{label}</Button>
        ))}
      </div>
    </div>
  );
}

function WorkHours() {
  const t = useText();
  const [from, to] = useStore((state) => state.settings.workHours);
  const hours = (first: number, last: number) => Array.from({length: last - first + 1}, (_, index) => [first + index, `${String(first + index).padStart(2, "0")}:00`] as const);

  return (
    <div className="setting">
      <span className="setting-title">{t("workHours")}</span>
      <div className="setting-options">
        <Select value={from} options={hours(0, to - 1)} onChange={(hour) => changeSettings({workHours: [hour, to]})} />
        <Select value={to} options={hours(from + 1, 24)} onChange={(hour) => changeSettings({workHours: [from, hour]})} />
      </div>
    </div>
  );
}

function SecondZone() {
  const t = useText();
  const zone = useStore((state) => state.settings.secondZone);
  const [text, setText] = useState(zone);
  const [wrong, setWrong] = useState(false);
  const change = (next: string) => {
    setText(next);
    const good = next.trim() === "" || isZone(next.trim());
    setWrong(!good);
    if (good) changeSettings({secondZone: next.trim()});
  };

  return (
    <div className="setting">
      <span className="setting-title">{t("secondZone")}</span>
      <div className="setting-options">
        <input className="field-input" value={text} placeholder="America/New_York" onChange={(event) => change(event.target.value ?? "")} />
        {wrong && <span className="form-hint form-warn">{t("zoneUnknown")}</span>}
      </div>
    </div>
  );
}

function Accounts() {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const statuses = useStore((state) => state.statuses);
  const lang = useStore((state) => state.settings.lang);

  return (
    <div className="accounts">
      {accounts.map(({id, config}, at) => (
        <div key={id} className="account">
          <span className="account-address">{config.address}</span>
          <span className={`account-status status-${statuses[id]?.state ?? "connecting"}`}>{statusText(statuses[id], t, lang)}</span>
          {at > 0 && <Button onClick={() => raiseAccount(id)}>{t("moveUp")}</Button>}
          <Button onClick={() => editAccount(id)}>{t("edit")}</Button>
        </div>
      ))}
      <div className="setting-options"><Button kind="main" onClick={() => editAccount(null)}>{t("addAccount")}</Button></div>
    </div>
  );
}

const KINDS = [["signature", "signatures", "newSignature"], ["template", "templates", "newTemplate"], ["text", "quickTexts", "newQuickText"]] as const;

function Snippets() {
  const t = useText();
  const snippets = useStore((state) => state.snippets);

  return (
    <div className="accounts">
      {KINDS.map(([kind, title, add]) => (
        <div key={kind} className="snippets">
          <span className="snippets-title">{t(title)}</span>
          {snippets.filter((snippet) => snippet.kind === kind).map((snippet) => (
            <div key={snippet.id} className="account">
              <span className="account-address">{snippet.name}</span>
              <Button onClick={() => void editSnippet(snippet)}>{t("edit")}</Button>
              <Button onClick={() => void removeSnippet(snippet.id)}>{t("removeYes")}</Button>
            </div>
          ))}
          <div className="setting-options"><Button onClick={() => void editSnippet({id: 0, kind, name: "", subject: "", html: ""})}>{t(add)}</Button></div>
        </div>
      ))}
    </div>
  );
}

function Shortcut({text, children}: {text: string; children: ReactNode}) {
  return (
    <div className="shortcut">
      <span className="shortcut-text">{text}</span>
      <span className="keys">{children}</span>
    </div>
  );
}

const LIST_SHORTCUTS: [TextKey, string][] = [
  ["search", "Ctrl+K / Ctrl+E"],
  ["nextMail", "↑ / ↓"],
  ["extendSelection", "Shift+↑ / Shift+↓"],
  ["firstLast", "Home / End"],
  ["openThread", "→ / ←"],
  ["openMail", "Enter"],
  ["back", "Esc"],
];

const HOURS = Array.from({length: 24}, (_, hour) => [hour, `${hour}:00`] as const);

function Notifications() {
  const t = useText();
  const {quiet, muted} = useStore((state) => state.settings);
  const accounts = useStore((state) => state.accounts);
  const [from, to] = quiet;
  const register = async () => {
    try {
      await ask("app/defaultMail", undefined);
    } catch (error) {
      showFailure(error);
    }
  };

  return (
    <>
      <span className="settings-sub">{t("notifications")}</span>
      <Choice name="notify" title={t("notifications")} options={[[true, t("on")], [false, t("off")]]} />
      <Choice name="sound" title={t("sound")} options={[[true, t("on")], [false, t("off")]]} />
      <div className="setting">
        <span className="setting-title">{t("quietHours")}</span>
        <div className="setting-options">
          <Button active={from === to} onClick={() => changeSettings({quiet: from === to ? [22, 7] : [0, 0]})}>{t(from === to ? "off" : "turnOff")}</Button>
          {from !== to && <Select value={from} options={HOURS} onChange={(hour) => changeSettings({quiet: [hour, to]})} />}
          {from !== to && <Select value={to} options={HOURS} onChange={(hour) => changeSettings({quiet: [from, hour]})} />}
        </div>
      </div>
      {accounts.length > 1 && (
        <div className="setting">
          <span className="setting-title">{t("perAccount")}</span>
          <div className="setting-options">
            {accounts.map(({id, config}) => (
              <Button key={id} active={!muted.includes(id)} onClick={() => changeSettings({muted: muted.includes(id) ? muted.filter((entry) => entry !== id) : [...muted, id]})}>
                {config.address}
              </Button>
            ))}
          </div>
        </div>
      )}
      <Choice name="counter" title={t("counter")} options={[[true, t("on")], [false, t("off")]]} />
      <Choice name="tray" title={t("onClose")} options={[[false, t("quit")], [true, t("keepRunning")]]} />
      <div className="setting">
        <span className="setting-title">{t("defaultApp")}</span>
        <div className="setting-options"><Button onClick={() => void register()}>{t("chooseInWindows")}</Button></div>
      </div>
    </>
  );
}

function About() {
  const t = useText();
  const [version, setVersion] = useState("");
  useEffect(() => {
    ask("app/info", undefined).then((info) => setVersion(info.version), showFailure);
  }, []);

  return (
    <>
      <span className="settings-sub">{t("about")}</span>
      <img className="about" src="banner.png" />
      {version !== "" && <span className="about-version">{`RE:WTF ${version}`}</span>}
    </>
  );
}

const LANGUAGES = (Object.keys(languages) as Lang[]).map((lang) => [lang, languages[lang].name] as const);

const reducedMotion = () => window.matchMedia("(prefers-reduced-motion: reduce)").matches;

export default function SettingsView() {
  const t = useText();

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t("settings")}</span>
        <Button keys="Esc" onClick={() => setView("mail")}>{t("back")}</Button>
      </div>
      <span className="settings-sub">{t("accounts")}</span>
      <Accounts />
      <span className="settings-sub">{t("mails")}</span>
      <Choice name="threads" title={t("conversations")} options={[[true, t("grouped")], [false, t("separate")]]} />
      <Choice name="inboxOpens" title={t("inboxOpens")} options={[["outlook", t("focusedOutlook")], ["all", t("all")], ["focused", t("focused")]]} />
      <div className="setting">
        <span className="setting-title">{t("organize")}</span>
        <div className="setting-options"><Button onClick={() => setView("organize")}>{t("open")}</Button></div>
      </div>
      <Notifications />
      <span className="settings-sub">{t("calendar")}</span>
      <Choice name="weekStart" title={t("weekStarts")} options={[[1, t("monday")], [0, t("sunday")]]} />
      <Choice name="weekNumbers" title={t("weekNumbers")} options={[[true, t("on")], [false, t("off")]]} />
      <WorkHours />
      <Choice name="defaultAlarm" title={t("remind")} options={[[-1, t("off")], [5, "5 min"], [15, "15 min"], [30, "30 min"], [60, "1 h"], [24 * 60, "1 d"]]} />
      <Choice name="holidays" title={t("holidays")} options={[["", t("off")], ...COUNTRIES.map((country) => [country, country] as const)]} />
      <SecondZone />
      <span className="settings-sub">{t("writing")}</span>
      <Choice name="undoSend" title={t("undoSend")} options={[[0, t("off")], [5, "5 s"], [10, "10 s"], [30, "30 s"]]} />
      <Choice name="plainText" title={t("newMailAs")} options={[[false, t("formatted")], [true, t("plainText")]]} />
      <Choice name="spelling" title={t("spelling")} options={[[true, t("on")], [false, t("off")]]} />
      <Choice name="warnOutside" title={t("warnOutside")} options={[[true, t("on")], [false, t("off")]]} />
      <Snippets />
      <span className="settings-sub">{t("categories")}</span>
      <Categories />
      <span className="settings-sub">{t("look")}</span>
      <Choice name="theme" title={t("theme")} options={[["acid", t("acid")], ["blackout", t("blackout")], ["pink", t("pink")], ["light", t("light")]]} />
      <Choice name="effects" title={t("effects")} options={[["off", t("effectsOff")], ["mid", t("effectsMid")], ["full", t("effectsFull")]]} />
      {reducedMotion() && <span className="setting-note">{t("reducedMotion")}</span>}
      <Choice name="tone" title={t("tone")} options={[["raw", t("raw")], ["clean", t("clean")]]} />
      <Choice name="lang" title={t("language")} options={LANGUAGES} />
      <Choice name="readFocus" title={t("readFocus")} options={[[false, t("off")], [true, t("on")]]} />
      <span className="setting-note">{t("readFocusHint")}</span>
      <Choice name="density" title={t("density")} options={[["compact", t("compact")], ["roomy", t("roomy")]]} />
      <Choice name="pane" title={t("pane")} options={[["right", t("right")], ["bottom", t("bottom")], ["off", t("off")]]} />

      <span className="settings-sub">{t("backup")}</span>
      <div className="setting">
        <span className="setting-title">{t("settings")}</span>
        <div className="setting-options">
          <Button onClick={() => void exportSettings()}>{t("exportSettings")}</Button>
          <Button onClick={() => void importSettings()}>{t("importSettings")}</Button>
        </div>
      </div>
      <span className="setting-note">{t("backupHint")}</span>

      <span className="settings-sub">{t("shortcuts")}</span>
      <Choice name="keys" title={t("extraKeys")} options={[["outlook", t("off")], ["gmail", "Gmail"], ["vim", "Vim"]]} />
      <div className="shortcuts">
        {LIST_SHORTCUTS.map(([text, keys]) => <Shortcut key={text} text={t(text)}>{keys}</Shortcut>)}
        {commands.filter((command) => command.keys).map((command) => (
          <Shortcut key={command.text} text={t(command.text)}>{command.keys!.split(" ").join(" / ")}</Shortcut>
        ))}
      </div>
      <About />
    </div>
  );
}
