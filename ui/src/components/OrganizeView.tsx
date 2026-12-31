import {useState, type ReactNode} from "react";
import {formatCount, longDate, type TextKey} from "../i18n";
import {accountName, folderName} from "../names";
import {listOf, parseTime, raiseItem, removeItem, runRule, saveItem, setVerdict, type ItemOf} from "../organizer";
import {runSearch, setView, showFailure, showToast, useStore} from "../store";
import {ask} from "../host";
import type {Act, Cleanup, Field as RuleField, ListData, ListKind, Op, Rule, Step, Test, Vacation} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import Field, {Row} from "./Field";
import Options from "./Options";
import Select from "./Select";

type OrderKind = Exclude<ListKind, "note">;
type Draft = {[K in OrderKind]: {kind: K; id?: number; data: ListData[K]}}[OrderKind];
type FormProps<K extends OrderKind> = {data: ListData[K]; onChange: (data: ListData[K]) => void};

const FIELDS: [RuleField, TextKey][] = [
  ["from", "fieldFrom"], ["to", "fieldTo"], ["subject", "subject"], ["text", "fieldText"], ["attachment", "attachment"], ["toMe", "toMe"], ["bulk", "fieldBulk"],
];
const OPS: [Op, TextKey][] = [["has", "opHas"], ["is", "opIs"], ["starts", "opStarts"], ["ends", "opEnds"], ["not", "opNot"]];
const ACTS: [Act["kind"], TextKey][] = [
  ["move", "doMove"], ["label", "doLabel"], ["read", "doRead"], ["flag", "doFlag"], ["pin", "doPin"], ["archive", "doArchive"], ["delete", "doDelete"], ["junk", "doJunk"],
];
const NEEDS_TEXT = new Set<RuleField>(["from", "to", "subject", "text"]);

const newTest = (): Test => ({field: "from", op: "has", value: ""});
const START: {[K in OrderKind]: () => ListData[K]} = {
  rule: () => ({name: "", on: true, account: 0, all: true, when: [newTest()], do: [{kind: "read"}], stop: false}),
  step: () => ({name: "", do: [{kind: "read"}, {kind: "archive"}]}),
  search: () => ({name: "", text: ""}),
  cleanup: () => ({on: true, account: 0, folder: "", days: 30, action: "trash"}),
  vacation: () => ({on: true, server: false, account: 0, from: Date.now(), to: 0, subject: "", text: ""}),
};

const replaceAt = <T,>(list: readonly T[], at: number, item: T) => list.map((entry, index) => (index === at ? item : entry));
const without = <T,>(list: readonly T[], at: number) => list.filter((_, index) => index !== at);

function useFolderOptions(account: number): [string, string][] {
  const t = useText();
  const folders = useStore((state) => state.folders);
  const accounts = useStore((state) => state.accounts);
  const many = accounts.length > 1 && account === 0;

  return folders
    .filter((folder) => account === 0 || folder.account === account)
    .map((folder) => {
      const owner = many ? `${accountName(accounts.find(({id}) => id === folder.account))} / ` : "";

      return [folder.id, owner + folderName(folder, t)];
    });
}

function AccountRow({value, any, onChange}: {value: number; any: boolean; onChange: (account: number) => void}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const options = accounts.map((account) => [account.id, accountName(account)] as const);

  return <Options label={t("account")} value={value} options={any ? [[0, t("allAccounts")], ...options] : options} onChange={onChange} />;
}

function Acts({acts, account, onChange}: {acts: readonly Act[]; account: number; onChange: (acts: Act[]) => void}) {
  const t = useText();
  const folders = useFolderOptions(account);
  const categories = useStore((state) => state.categories).map(({keyword, name}) => [keyword, name] as const);
  const start = (kind: Act["kind"]): Act => ({kind, value: kind === "move" ? folders[0]?.[0] : kind === "label" ? categories[0]?.[0] : undefined});

  return (
    <Row label={t("thenDo")}>
      <div className="organize-lines">
        {acts.map((act, at) => (
          <div key={at} className="organize-line">
            <Select value={act.kind} options={ACTS.map(([kind, text]) => [kind, t(text)] as const)} onChange={(kind) => onChange(replaceAt(acts, at, start(kind)))} />
            {(act.kind === "move" || act.kind === "label") && (
              <Select value={act.value ?? ""} options={act.kind === "move" ? folders : categories} onChange={(value) => onChange(replaceAt(acts, at, {...act, value}))} />
            )}
            <Button onClick={() => onChange(without(acts, at))}>{t("removeYes")}</Button>
          </div>
        ))}
        <div className="organize-line"><Button onClick={() => onChange([...acts, {kind: "read"}])}>{t("addAction")}</Button></div>
      </div>
    </Row>
  );
}

function RuleForm({data, onChange}: FormProps<"rule">) {
  const t = useText();
  const change = (next: Partial<Rule>) => onChange({...data, ...next});
  const test = (at: number, next: Partial<Test>) => change({when: replaceAt(data.when, at, {...data.when[at], ...next})});

  return (
    <>
      <Field label={t("name")} value={data.name} autoFocus onChange={(name) => change({name})} />
      <AccountRow value={data.account} any onChange={(account) => change({account})} />
      <Options label={t("when")} value={data.all} options={[[true, t("allTrue")], [false, t("oneTrue")]]} onChange={(all) => change({all})} />
      <Row label="">
        <div className="organize-lines">
          {data.when.map((entry, at) => (
            <div key={at} className="organize-line">
              <Select value={entry.field} options={FIELDS.map(([field, text]) => [field, t(text)] as const)} onChange={(field) => test(at, {field})} />
              {NEEDS_TEXT.has(entry.field) && (
                <>
                  <Select value={entry.op} options={OPS.map(([op, text]) => [op, t(text)] as const)} onChange={(op) => test(at, {op})} />
                  <input className="field-input organize-input" value={entry.value} placeholder={t("severalValues")} onChange={(event) => test(at, {value: event.target.value ?? ""})} />
                </>
              )}
              <Button onClick={() => change({when: without(data.when, at)})}>{t("removeYes")}</Button>
            </div>
          ))}
          <div className="organize-line"><Button onClick={() => change({when: [...data.when, newTest()]})}>{t("addTest")}</Button></div>
        </div>
      </Row>
      <Acts acts={data.do} account={data.account} onChange={(acts) => change({do: acts})} />
      <Options label={t("nextRules")} value={data.stop} options={[[false, t("goOn")], [true, t("stopHere")]]} onChange={(stop) => change({stop})} />
    </>
  );
}

function StepForm({data, onChange}: FormProps<"step">) {
  const t = useText();

  return (
    <>
      <Field label={t("name")} value={data.name} autoFocus onChange={(name) => onChange({...data, name})} />
      <Acts acts={data.do} account={0} onChange={(acts) => onChange({...data, do: acts})} />
    </>
  );
}

function SearchForm({data, onChange}: FormProps<"search">) {
  const t = useText();

  return (
    <>
      <Field label={t("name")} value={data.name} autoFocus onChange={(name) => onChange({...data, name})} />
      <Field label={t("find")} value={data.text} placeholder="from:ada is:unread newer:7" onChange={(text) => onChange({...data, text})} />
      <span className="form-hint">{t("searchHint")}</span>
    </>
  );
}

function CleanupForm({data, onChange}: FormProps<"cleanup">) {
  const t = useText();
  const change = (next: Partial<Cleanup>) => onChange({...data, ...next});
  const folders = useFolderOptions(data.account);

  return (
    <>
      <AccountRow value={data.account} any={false} onChange={(account) => change({account, folder: ""})} />
      <Row label={t("inFolder")}><Select value={data.folder} options={folders} onChange={(folder) => change({folder})} /></Row>
      <Options label={t("olderThan")} value={data.days} options={[7, 14, 30, 90, 365].map((days) => [days, `${days} ${t("days")}`] as const)} onChange={(days) => change({days})} />
      <Options label={t("thenDo")} value={data.action} options={[["trash", t("doDelete")], ["archive", t("doArchive")]] as const} onChange={(action) => change({action})} />
      <span className="form-hint">{t("cleanupHint")}</span>
    </>
  );
}

const pad = (value: number) => String(value).padStart(2, "0");
const dateText = (time: number) => {
  const date = new Date(time);

  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ${pad(date.getHours())}:${pad(date.getMinutes())}`;
};

function VacationForm({data, onChange}: FormProps<"vacation">) {
  const t = useText();
  const change = (next: Partial<Vacation>) => onChange({...data, ...next});
  const [from, setFrom] = useState(dateText(data.from));
  const [to, setTo] = useState(data.to > 0 ? dateText(data.to) : "");

  return (
    <>
      <AccountRow value={data.account} any={false} onChange={(account) => change({account})} />
      <Field label={t("startsAt")} value={from} onChange={(text) => {
        setFrom(text);
        change({from: parseTime(text) ?? Date.now()});
      }} />
      <Field label={t("endsAt")} value={to} placeholder={t("noEnd")} onChange={(text) => {
        setTo(text);
        change({to: text.trim() === "" ? 0 : parseTime(text) ?? -1});
      }} />
      {data.to < 0 && <span className="form-hint form-warn">{t("timeHint")}</span>}
      <Field label={t("subject")} value={data.subject} placeholder="Re: ..." onChange={(subject) => change({subject})} />
      <Row label={t("fieldText")}><textarea className="field-input organize-text" value={data.text} onChange={(event) => change({text: event.target.value ?? ""})} /></Row>
      <Options label={t("sentBy")} value={data.server} options={[[false, t("thisComputer")], [true, t("mailServer")]]} onChange={(server) => change({server})} />
      <span className="form-hint">{t(data.server ? "vacationServerHint" : "vacationHint")}</span>
    </>
  );
}

function Form({draft, onChange}: {draft: Draft; onChange: (draft: Draft) => void}) {
  switch (draft.kind) {
    case "rule": return <RuleForm data={draft.data} onChange={(data) => onChange({...draft, data})} />;
    case "step": return <StepForm data={draft.data} onChange={(data) => onChange({...draft, data})} />;
    case "search": return <SearchForm data={draft.data} onChange={(data) => onChange({...draft, data})} />;
    case "cleanup": return <CleanupForm data={draft.data} onChange={(data) => onChange({...draft, data})} />;
    case "vacation": return <VacationForm data={draft.data} onChange={(data) => onChange({...draft, data})} />;
  }
}

const filled = (acts: readonly Act[]) => acts.length > 0 && acts.every((act) => (act.kind !== "move" && act.kind !== "label") || act.value);

function isComplete({kind, data}: Draft): boolean {
  switch (kind) {
    case "rule":
      // A rule without conditions would hit all your mail.
      return data.name.trim() !== "" && data.when.length > 0 && filled(data.do) && data.when.every((test) => !NEEDS_TEXT.has(test.field) || test.value.trim() !== "");
    case "step": return data.name.trim() !== "" && filled(data.do);
    case "search": return data.name.trim() !== "" && data.text.trim() !== "";
    case "cleanup": return data.account > 0 && data.folder !== "";
    case "vacation": return data.account > 0 && data.text.trim() !== "" && data.to >= 0 && (data.to === 0 || data.to > data.from);
  }
}

function Section({title, hint, add, onAdd, children}: {title: TextKey; hint?: TextKey; add: TextKey; onAdd: () => void; children: ReactNode}) {
  const t = useText();

  return (
    <div className="accounts">
      <span className="settings-sub">{t(title)}</span>
      {hint && <span className="form-hint">{t(hint)}</span>}
      {children}
      <div className="setting-options"><Button onClick={onAdd}>{t(add)}</Button></div>
    </div>
  );
}

function Senders() {
  const t = useText();
  const verdicts = useStore((state) => state.verdicts);
  const [address, setAddress] = useState("");
  const add = (verdict: "blocked" | "safe") => {
    void setVerdict(address, verdict);
    setAddress("");
  };
  const valid = /^[^\s@]*@[^\s@]+$/.test(address.trim());

  return (
    <div className="accounts">
      <span className="settings-sub">{t("senders")}</span>
      <span className="form-hint">{t("sendersHint")}</span>
      {[...verdicts].map(([entry, verdict]) => (
        <div key={entry} className="account">
          <span className="account-address">{entry}</span>
          <span className="account-status">{t(verdict)}</span>
          <Button onClick={() => void setVerdict(entry, "")}>{t("removeYes")}</Button>
        </div>
      ))}
      <div className="organize-line">
        <input className="field-input organize-input" value={address} placeholder="ada@example.com / @example.com" onChange={(event) => setAddress(event.target.value ?? "")} />
        <Button disabled={!valid} kind="hot" onClick={() => add("blocked")}>{t("block")}</Button>
        <Button disabled={!valid} onClick={() => add("safe")}>{t("trustSender")}</Button>
      </div>
    </div>
  );
}

function RuleLine({item, first, onEdit}: {item: ItemOf<"rule">; first: boolean; onEdit: () => void}) {
  const t = useText();
  const {id, data} = item;
  const folders = useStore((state) => state.folders);
  const runOnInboxes = async () => {
    for (const folder of folders.filter(({kind, account}) => kind === "inbox" && (data.account === 0 || data.account === account))) await runRule(id, folder.id);
  };

  return (
    <div className="account">
      <span className="account-address">{data.name}</span>
      <Button active={data.on} onClick={() => void saveItem("rule", {...data, on: !data.on}, id).catch(showFailure)}>{t(data.on ? "on" : "off")}</Button>
      {!first && <Button onClick={() => void raiseItem(id)}>{t("moveUp")}</Button>}
      <Button onClick={() => void runOnInboxes()}>{t("runNow")}</Button>
      <Button onClick={onEdit}>{t("edit")}</Button>
      <Button onClick={() => void removeItem(id)}>{t("removeYes")}</Button>
    </div>
  );
}

// Microsoft and Google send the reply themselves, also when this computer is off.
function Absence() {
  const t = useText();
  const accounts = useStore((state) => state.accounts).filter(({config}) => config.signIn);
  const [open, setOpen] = useState(0);
  const [text, setText] = useState("");
  const [from, setFrom] = useState(() => dateText(Date.now()));
  const [to, setTo] = useState("");
  const [busy, setBusy] = useState(false);
  const start = parseTime(from);
  const end = to.trim() === "" ? 0 : parseTime(to);
  const good = start !== null && end !== null && (end === 0 || end > start);
  const save = async (words: string) => {
    setBusy(true);
    try {
      await ask("planner/absence", {account: open, text: words, from: words ? start! : 0, until: words ? end! : 0});
      showToast(words ? "saved" : "repliesOff");
      setOpen(0);
    } catch (error) {
      showFailure(error);
    }
    setBusy(false);
  };
  if (accounts.length === 0) return null;

  return (
    <>
      <div className="setting-options">
        {accounts.map((account) => <Button key={account.id} active={open === account.id} onClick={() => setOpen(open === account.id ? 0 : account.id)}>{`${t("autoReply")}: ${accountName(account)}`}</Button>)}
      </div>
      {open > 0 && (
        <div className="form-part">
          <span className="form-hint">{t("autoReplyHint")}</span>
          <Field label={t("startsAt")} value={from} onChange={setFrom} />
          <Field label={t("endsAt")} value={to} placeholder={t("noEnd")} onChange={setTo} />
          {!good && <span className="form-hint form-warn">{t("timeHint")}</span>}
          <Row label={t("fieldText")}><textarea className="field-input organize-text" value={text} onChange={(event) => setText(event.target.value ?? "")} /></Row>
          <div className="setting-options">
            <Button kind="main" disabled={busy || !good || text.trim() === ""} onClick={() => void save(text)}>{t("turnOn")}</Button>
            <Button disabled={busy} onClick={() => void save("")}>{t("turnOff")}</Button>
          </div>
        </div>
      )}
    </>
  );
}

function OnServer() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const accounts = useStore((state) => state.accounts).filter(({config}) => !config.signIn && config.imap.protocol !== "pop3");
  const [busy, setBusy] = useState(false);
  const install = async (account: number) => {
    setBusy(true);
    try {
      const {skipped} = await ask("organize/server", {account});
      if (skipped > 0) showToast("rulesPartly", formatCount(skipped, lang));
      else showToast("rulesInstalled");
    } catch (error) {
      showFailure(error);
    }
    setBusy(false);
  };
  if (accounts.length === 0) return null;

  return (
    <>
      <span className="form-hint">{t("onServerHint")}</span>
      <div className="setting-options">
        {accounts.map((account) => <Button key={account.id} disabled={busy} onClick={() => void install(account.id)}>{`${t("putOnServer")}: ${accountName(account)}`}</Button>)}
      </div>
    </>
  );
}

export default function OrganizeView() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const lists = useStore((state) => state.lists);
  const accounts = useStore((state) => state.accounts);
  const folders = useStore((state) => state.folders);
  const [draft, setDraft] = useState<Draft | null>(null);
  const [busy, setBusy] = useState(false);

  const make = (kind: OrderKind) => {
    const data = START[kind]();
    if ((kind === "cleanup" || kind === "vacation") && "account" in data) data.account = accounts[0]?.id ?? 0;
    setDraft({kind, data} as Draft);
  };
  const save = async () => {
    if (!draft || busy) return;
    setBusy(true);
    try {
      await saveItem(draft.kind, draft.data, draft.id);
      setDraft(null);
    } catch (error) {
      showFailure(error);
    }
    setBusy(false);
  };
  const edit = (item: Draft) => setDraft({kind: item.kind, id: item.id, data: item.data} as Draft);
  const buttons = (item: Draft & {id: number}) => (
    <>
      <Button onClick={() => edit(item)}>{t("edit")}</Button>
      <Button onClick={() => void removeItem(item.id)}>{t("removeYes")}</Button>
    </>
  );

  if (draft) {
    return (
      <div className="settings">
        <div className="settings-head"><span className="list-title">{t(TITLES[draft.kind])}</span></div>
        <Form draft={draft} onChange={setDraft} />
        <div className="setting-options">
          <Button kind="main" disabled={busy || !isComplete(draft)} onClick={() => void save()}>{t("save")}</Button>
          <Button onClick={() => setDraft(null)}>{t("cancel")}</Button>
        </div>
      </div>
    );
  }

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t("organize")}</span>
        <Button keys="Esc" onClick={() => setView("mail")}>{t("back")}</Button>
      </div>
      <Section title="rules" hint="rulesHint" add="newRule" onAdd={() => make("rule")}>
        {listOf(lists, "rule").map((item, at) => <RuleLine key={item.id} item={item} first={at === 0} onEdit={() => edit(item)} />)}
        <OnServer />
      </Section>
      <Section title="steps" hint="stepsHint" add="newStep" onAdd={() => make("step")}>
        {listOf(lists, "step").map((item) => <div key={item.id} className="account"><span className="account-address">{item.data.name}</span>{buttons(item)}</div>)}
      </Section>
      <Section title="savedSearches" add="newSearch" onAdd={() => make("search")}>
        {listOf(lists, "search").map((item) => (
          <div key={item.id} className="account">
            <span className="account-address">{`${item.data.name}   ${item.data.text}`}</span>
            <Button onClick={() => void runSearch(item.data.text, item.data.name)}>{t("open")}</Button>
            {buttons(item)}
          </div>
        ))}
      </Section>
      <Senders />
      <Section title="vacation" add="newVacation" onAdd={() => make("vacation")}>
        <Absence />
        {listOf(lists, "vacation").map((item) => (
          <div key={item.id} className="account">
            <span className="account-address">
              {`${accountName(accounts.find(({id}) => id === item.data.account))}   ${longDate(item.data.from, lang)} - ${item.data.to > 0 ? longDate(item.data.to, lang) : t("noEnd")}`}
            </span>
            <Button active={item.data.on} onClick={() => void saveItem("vacation", {...item.data, on: !item.data.on}, item.id).catch(showFailure)}>{t(item.data.on ? "on" : "off")}</Button>
            {buttons(item)}
          </div>
        ))}
      </Section>
      <Section title="cleanups" hint="cleanupHint" add="newCleanup" onAdd={() => make("cleanup")}>
        {listOf(lists, "cleanup").map((item) => {
          const folder = folders.find(({id}) => id === item.data.folder);

          return (
            <div key={item.id} className="account">
              <span className="account-address">{`${folder ? folderName(folder, t) : "?"}   ${item.data.days} ${t("days")}   ${t(item.data.action === "trash" ? "doDelete" : "doArchive")}`}</span>
              <Button active={item.data.on} onClick={() => void saveItem("cleanup", {...item.data, on: !item.data.on}, item.id).catch(showFailure)}>{t(item.data.on ? "on" : "off")}</Button>
              {buttons(item)}
            </div>
          );
        })}
      </Section>
    </div>
  );
}

const TITLES: Record<OrderKind, TextKey> = {rule: "rule", step: "step", search: "savedSearch", cleanup: "cleanup", vacation: "vacation"};
