import {useMemo, useState, type ReactNode} from "react";
import {formatCount, language, type TextKey} from "../i18n";
import {allMails} from "../mailbox";
import {revealMail, showFailure, showToast, useStore} from "../store";
import {useText} from "../useText";
import {lasted, wrap, yearsWithMail, type Top} from "../wrapped";
import Button from "./Button";

type Look = "main" | "hot" | "cool" | "plain";

function Tile({look = "plain", wide, title, value, children, onClick}: {look?: Look; wide?: boolean; title: string; value?: string; children?: ReactNode; onClick?: () => void}) {
  return (
    <div className={`tile tile-${look}${wide ? " tile-wide" : ""}${onClick ? " tile-link" : ""}`} onClick={onClick}>
      <span className="tile-title">{title}</span>
      {value !== undefined && <span className="tile-value">{value}</span>}
      {children}
    </div>
  );
}

function Bars({values, labels, best}: {values: number[]; labels: string[]; best: number}) {
  const most = Math.max(1, ...values);

  return (
    <div className="bars">
      {values.map((value, at) => (
        <div key={at} className="bar-slot">
          <div className={`bar${at === best ? " bar-best" : ""}`} style={{height: Math.max(2, Math.round((value / most) * 90))}} />
          <span className="bar-label">{labels[at]}</span>
        </div>
      ))}
    </div>
  );
}

export default function WrappedView() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const revision = useStore((state) => state.revision);
  const years = useMemo(yearsWithMail, [revision]);
  const [chosen, setYear] = useState<number | null>(null);
  const year = chosen ?? years[0] ?? new Date().getFullYear();
  const data = useMemo(() => wrap(year), [year, revision]);
  const number = (value: number) => formatCount(value, lang);
  const time = (ms: number) => {
    const [amount, unit] = lasted(ms);

    return `${number(amount)} ${t(unit)}`;
  };
  const mails = (value: number) => `${number(value)} ${value === 1 ? "mail" : t("wrapMails")}`;
  const day = (at: number) => `${new Date(at).getDate()} ${language(lang).months[new Date(at).getMonth()]}`;
  const share = data.received > 0 ? Math.round((data.bulk / data.received) * 100) : 0;
  const ranking = (title: TextKey, list: Top[]) => (
    <Tile wide title={t(title)}>
      {list.map(({name, count}, at) => (
        <div key={name} className="rank">
          <span className={`rank-place${at === 0 ? " rank-first" : ""}`}>{String(at + 1)}</span>
          <span className="rank-name">{name}</span>
          <span className="rank-count">{number(count)}</span>
        </div>
      ))}
      {list.length === 0 && <span className="tile-note">{t("wrapNobody")}</span>}
    </Tile>
  );
  // Only numbers: who you write with stays yours.
  const copy = () => {
    const lines = [
      `${t("wrapped")} ${year}`,
      `${t("wrapReceived")}: ${number(data.received)}`, `${t("wrapSent")}: ${number(data.sent)}`, `${t("wrapBulk")}: ${share}%`,
      ...(data.slowest ? [`${t("wrapSlowest")}: ${time(data.slowest.ms)}`] : []),
      ...(data.fastest ? [`${t("wrapFastest")}: ${time(data.fastest.ms)}`] : []),
      ...(data.monday ? [`${t("wrapMonday")}: ${day(data.monday.day)} (${number(data.monday.count)})`] : []),
      `${t("wrapNight")}: ${number(data.night)}`,
    ];
    navigator.clipboard.writeText(lines.join("\n")).then(() => showToast("wrapCopied"), showFailure);
  };

  if (allMails().length === 0) return <div className="reader-empty"><span className="empty-text">{t("wrapEmpty")}</span></div>;

  return (
    <div className="scroller wrapped">
      <div className="wrap-head">
        <span className="wrap-title">{t("wrapped")}</span>
        <span className="wrap-year">{String(year)}</span>
      </div>
      <div className="wrap-tools">
        {years.map((one) => <Button key={one} active={one === year} onClick={() => setYear(one)}>{String(one)}</Button>)}
        <Button kind="main" onClick={copy}>{t("wrapCopy")}</Button>
      </div>
      <div className="tiles">
        <Tile look="main" title={t("wrapReceived")} value={number(data.received)} />
        <Tile look="hot" title={t("wrapSent")} value={number(data.sent)} />
        <Tile title={t("wrapBulk")} value={`${share}%`}><span className="tile-note">{`${number(data.bulk)} / ${number(data.received)}`}</span></Tile>
        <Tile look="cool" title={t("wrapFiles")} value={number(data.attachments)} />
        {ranking("wrapFrom", data.from)}
        {ranking("wrapTo", data.to)}
        {data.slowest && <Tile look="hot" wide title={t("wrapSlowest")} value={time(data.slowest.ms)} onClick={() => revealMail(data.slowest!.mail)}>
          <span className="tile-note">{`${data.slowest.name}: ${data.slowest.subject}`}</span>
        </Tile>}
        {data.fastest && <Tile look="main" wide title={t("wrapFastest")} value={time(data.fastest.ms)} onClick={() => revealMail(data.fastest!.mail)}>
          <span className="tile-note">{`${data.fastest.name}: ${data.fastest.subject}`}</span>
        </Tile>}
        {data.monday && <Tile wide title={t("wrapMonday")} value={day(data.monday.day)}>
          <span className="tile-note">{mails(data.monday.count)}</span>
        </Tile>}
        {data.longest && <Tile look="cool" wide title={t("wrapLongest")} value={mails(data.longest.count)} onClick={() => revealMail(data.longest!.mail)}>
          <span className="tile-note">{data.longest.subject}</span>
        </Tile>}
        <Tile title={t("wrapNight")} value={number(data.night)}><span className="tile-note">{t("wrapNightNote")}</span></Tile>
        <Tile title={t("wrapWeekend")} value={number(data.weekend)}><span className="tile-note">{t("wrapWeekendNote")}</span></Tile>
        <Tile wide title={`${t("wrapBusiest")}: ${data.busiest}:00`}><Bars values={data.hours} best={data.busiest} labels={data.hours.map((_, at) => (at % 6 === 0 ? String(at) : ""))} /></Tile>
        <Tile wide title={t("wrapMonths")}><Bars values={data.months} best={data.months.indexOf(Math.max(...data.months))} labels={language(lang).months.map((name) => name.slice(0, 3))} /></Tile>
      </div>
    </div>
  );
}
