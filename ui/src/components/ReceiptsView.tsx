import {useEffect, useMemo, useState} from "react";
import {useEscape} from "../escape";
import {ask} from "../host";
import {formatCount, shortDate} from "../i18n";
import {allMails} from "../mailbox";
import {openMenu} from "../menu";
import {mailCard} from "../projects";
import {amountText, csvOf, findReceipts, parseAmount, totals, withMail, yearsOf, type ReceiptRow} from "../receipts";
import {revealMail, setDialog, showFailure, showToast, useStore} from "../store";
import type {Receipt, ReceiptKind} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import Icon from "./Icon";
import Select from "./Select";

const KINDS: readonly ReceiptKind[] = ["invoice", "receipt", "ticket", "parcel"];
const PAGE = 200;

function Correct({row, onSave, onClose}: {row: ReceiptRow; onSave: (next: Receipt) => void; onClose: () => void}) {
  const t = useText();
  const comma = useStore((state) => state.settings.lang) === "nl";
  const [kind, setKind] = useState(row.kind);
  const [amount, setAmount] = useState(row.cents < 0 ? "" : amountText(row.cents, "", comma).trim());
  const [currency, setCurrency] = useState(row.currency || "EUR");
  const cents = amount.trim() === "" ? -1 : parseAmount(amount);
  const save = () => cents !== null && onSave({mail: row.mail, kind, cents, currency: cents < 0 ? "" : currency});

  return (
    <div className="receipt-edit">
      <Select value={kind} options={KINDS.map((one) => [one, t(one)] as const)} onChange={setKind} />
      <input className="field-input receipt-amount-input" autoFocus value={amount} placeholder={t("amount")} onChange={(event) => setAmount(event.target.value ?? "")}
        onKeyDown={(event) => event.key === "Enter" && save()} />
      <Select value={currency} options={[["EUR", "€"], ["USD", "$"], ["GBP", "£"]]} onChange={setCurrency} />
      <Button kind="main" disabled={cents === null} onClick={save}>{t("save")}</Button>
      <Button keys="Esc" onClick={onClose}>{t("cancel")}</Button>
    </div>
  );
}

export default function ReceiptsView() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const comma = lang === "nl";
  const revision = useStore((state) => state.revision);
  const mails = allMails().length;
  const [found, setFound] = useState<Receipt[] | null>(null);
  const [kind, setKind] = useState<ReceiptKind | null>(null);
  const [year, setYear] = useState(0); // 0: all of them
  const [text, setText] = useState("");
  const [limit, setLimit] = useState(PAGE);
  const [editing, setEditing] = useState<number | null>(null);
  useEscape(editing !== null, () => setEditing(null));

  useEffect(() => {
    let gone = false;
    findReceipts(() => gone).then((next) => !gone && setFound(next), (error) => !gone && showFailure(error));

    return () => {
      gone = true;
    };
  }, [mails]);

  const rows = useMemo(() => withMail(found ?? []), [found, revision]);
  const years = useMemo(() => yearsOf(rows), [rows]);
  const word = text.trim().toLowerCase();
  const inPeriod = rows.filter(({of}) => (year === 0 || new Date(of.date).getFullYear() === year) && (word === "" || `${of.from} ${of.address} ${of.subject}`.toLowerCase().includes(word)));
  const shown = inPeriod.filter((row) => kind === null || row.kind === kind);

  const change = async (next: Receipt | null, mail: number) => {
    try {
      await ask("receipts/change", next ?? {mail, kind: "", cents: -1, currency: ""});
      setFound((all) => (all ?? []).flatMap((one) => (one.mail === mail ? (next ? [next] : []) : [one])));
      setEditing(null);
    } catch (error) {
      showFailure(error);
    }
  };
  const save = async () => {
    try {
      const heads = [t("date"), t("receiptKind"), t("sender"), t("mailAddress"), t("subject"), t("amount"), t("currency")];
      const {name} = await ask("files/saveText", {name: `rewtf-${t("receipts").toLowerCase().replace(/[^a-z]+/g, "-")}${year ? `-${year}` : ""}.csv`, text: csvOf(shown, heads, t, comma)});
      if (name) showToast("savedIn", name);
    } catch (error) {
      showFailure(error);
    }
  };

  return (
    <div className="calendar">
      <div className="cal-main">
        <div className="toolbar">
          <input className="field-input receipt-search" value={text} placeholder={t("receiptSearch")} onChange={(event) => setText(event.target.value ?? "")} />
          <Button kind="main" disabled={shown.length === 0} onClick={() => void save()}>{t("toExcel")}</Button>
        </div>
        <div className="scroller receipt-list">
          {shown.slice(0, limit).map((row) => (row.mail === editing ? (
            <Correct key={row.mail} row={row} onSave={(next) => void change(next, row.mail)} onClose={() => setEditing(null)} />
          ) : (
            <button key={row.mail} className="receipt" onClick={() => revealMail(row.mail)} onContextMenu={(event) => openMenu(event, [
              {text: "open", run: () => revealMail(row.mail)},
              {text: "correctReceipt", run: () => setEditing(row.mail)},
              {text: "addToProject", run: () => setDialog({kind: "project", cards: [mailCard(row.of)]})}, "line",
              {text: "notReceipt", hot: true, run: () => void change(null, row.mail)},
            ])}>
              <span className={`receipt-kind receipt-${row.kind}`}>{t(row.kind)}</span>
              <div className="receipt-what">
                <span className="receipt-from">{row.of.from || row.of.address}</span>
                <span className="receipt-subject">{row.of.subject}</span>
              </div>
              {row.of.signals !== "" && <div className="receipt-warn"><Icon name="warn" /><span>{t("suspicious")}</span></div>}
              <span className="receipt-amount">{row.cents < 0 ? "" : amountText(row.cents, row.currency, comma)}</span>
              <span className="receipt-date">{shortDate(row.of.date, lang)}</span>
            </button>
          )))}
          {shown.length > limit && <Button onClick={() => setLimit(limit + PAGE)}>{t("more")}</Button>}
          {shown.length === 0 && <span className="empty">{t(found ? "noReceipts" : "receiptsBusy")}</span>}
        </div>
      </div>
      <div className="cal-side">
        <span className="settings-sub cal-side-title">{t("total")}</span>
        {totals(shown).map(([currency, cents]) => <span key={currency} className="receipt-total">{amountText(cents, currency, comma)}</span>)}
        <span className="receipt-hint">{t("receiptsHint")}</span>
        <span className="settings-sub cal-side-title">{t("receiptKind")}</span>
        <Button active={kind === null} onClick={() => setKind(null)}>{`${t("everything")} ${formatCount(inPeriod.length, lang)}`}</Button>
        {KINDS.map((one) => (
          <Button key={one} active={kind === one} onClick={() => setKind(one)}>{`${t(one)} ${formatCount(inPeriod.filter((row) => row.kind === one).length, lang)}`}</Button>
        ))}
        <span className="settings-sub cal-side-title">{t("receiptPeriod")}</span>
        <Button active={year === 0} onClick={() => setYear(0)}>{t("everything")}</Button>
        {years.map((one) => <Button key={one} active={year === one} onClick={() => setYear(one)}>{String(one)}</Button>)}
      </div>
    </div>
  );
}
