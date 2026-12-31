import {useState} from "react";
import {dateText, parseDate} from "../dates";
import {language, type TextKey} from "../i18n";
import {buildRepeat, nthOf, parseRepeat, type Every, type Repeat} from "../repeat";
import {useStore} from "../store";
import {useText} from "../useText";
import Button from "./Button";
import Field, {Row} from "./Field";
import Options from "./Options";

const EVERY: [Every | "", TextKey][] = [["", "never"], ["DAILY", "daily"], ["WEEKLY", "weekly"], ["MONTHLY", "monthly"], ["YEARLY", "yearly"]];

export default function RepeatFields({rule, start, allDay, onChange}: {rule: string; start: number; allDay: boolean; onChange: (rule: string) => void}) {
  const t = useText();
  const {lang, weekStart} = useStore((state) => state.settings);
  const repeat = rule === "" ? null : parseRepeat(rule, start);
  const [until, setUntil] = useState(repeat && repeat.until > 0 ? dateText(repeat.until) : "");
  const change = (next: Partial<Repeat>) => repeat && onChange(buildRepeat({...repeat, ...next}, start, allDay));
  const choose = (every: Every | "") => onChange(every === "" ? "" : buildRepeat(
    {step: 1, until: 0, count: 0, ...repeat, every, days: every === "WEEKLY" ? [new Date(start).getDay()] : [], nth: 0}, start, allDay,
  ));

  return (
    <>
      <Options<Every | ""> label={t("repeats")} value={rule === "" ? "" : (repeat?.every ?? ("" as const))} options={EVERY.map(([every, text]) => [every, t(text)])} onChange={choose} />
      {rule !== "" && !repeat && <span className="form-hint form-warn">{t("customRepeat")}</span>}
      {repeat && (
        <>
          <Row label={t("everyStep")}>
            <div className="setting-options">
              <Button disabled={repeat.step <= 1} onClick={() => change({step: repeat.step - 1})}>-</Button>
              <span className="cal-step">{repeat.step}</span>
              <Button onClick={() => change({step: repeat.step + 1})}>+</Button>
            </div>
          </Row>
          {repeat.every === "WEEKLY" && (
            <Row label={t("onDays")}>
              <div className="setting-options">
                {Array.from({length: 7}, (_, index) => (index + weekStart) % 7).map((day) => {
                  const days = repeat.days.length > 0 ? repeat.days : [new Date(start).getDay()];
                  const on = days.includes(day);

                  return (
                    <Button key={day} active={on} disabled={on && days.length === 1} onClick={() => change({days: on ? days.filter((one) => one !== day) : [...days, day]})}>
                      {language(lang).days[day]!.slice(0, 2)}
                    </Button>
                  );
                })}
              </div>
            </Row>
          )}
          {repeat.every === "MONTHLY" && (
            <Options label={t("onDays")} value={repeat.nth !== 0} onChange={(on) => change({nth: on ? nthOf(start) : 0})}
              options={[[false, `${t("dayNumber")} ${new Date(start).getDate()}`], [true, `${nthOf(start) < 0 ? t("lastOf") : `${nthOf(start)}.`} ${language(lang).days[new Date(start).getDay()]}`]]} />
          )}
          <Options label={t("repeatEnds")} value={repeat.count > 0 ? "count" : until !== "" || repeat.until > 0 ? "until" : "never"}
            options={[["never", t("never")], ["until", t("onDate")], ["count", t("afterTimes")]]}
            onChange={(kind) => {
              const last = start + 90 * 86_400_000;
              setUntil(kind === "until" ? dateText(last) : "");
              change({count: kind === "count" ? 10 : 0, until: kind === "until" ? parseDate(dateText(last))! : 0});
            }} />
          {repeat.count > 0 && (
            <Row label={t("times")}>
              <div className="setting-options">
                <Button disabled={repeat.count <= 1} onClick={() => change({count: repeat.count - 1})}>-</Button>
                <span className="cal-step">{repeat.count}</span>
                <Button onClick={() => change({count: repeat.count + 1})}>+</Button>
              </div>
            </Row>
          )}
          {repeat.count === 0 && until !== "" && (
            <Field label={t("lastDay")} value={until} placeholder="2027-06-30" onChange={(text) => {
              setUntil(text);
              const day = parseDate(text);
              if (day) change({until: day});
            }} />
          )}
        </>
      )}
    </>
  );
}
