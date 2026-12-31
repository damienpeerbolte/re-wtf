import {errorKey} from "../i18n";
import {accountName} from "../names";
import {editAccount, useStore} from "../store";
import type {Part} from "../types";
import {useText} from "../useText";
import Button from "./Button";

// What went wrong while fetching calendars, contacts or tasks.
export default function Problems({part}: {part: Part}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const planners = useStore((state) => state.planners);

  return accounts.flatMap((account) => (planners[account.id]?.problems ?? []).filter(({kind}) => kind === part).map((problem) => (
    <div key={account.id} className="form-problem">
      <span className="form-problem-title">{`${accountName(account)}: ${t(errorKey(problem.code))}`}</span>
      {problem.detail && <span className="form-detail">{problem.detail}</span>}
      <div className="setting-options"><Button onClick={() => editAccount(account.id)}>{t("editAccount")}</Button></div>
    </div>
  )));
}
