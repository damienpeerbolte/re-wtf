import {useMemo} from "react";
import {sendersOf, writeMail} from "../compose";
import {useStore} from "../store";
import type {Mail, MailHeader} from "../types";
import {useText} from "../useText";
import {countVotes, voteOptions} from "../votes";
import Button from "./Button";

export default function Votes({mail, header}: {mail: Mail; header: MailHeader}) {
  const t = useText();
  const account = useStore((state) => state.accounts.find((one) => one.id === mail.account));
  const folders = useStore((state) => state.folders);
  const rows = useStore((state) => state.rows); // new mail may bring votes
  const options = useMemo(() => voteOptions(header.votes), [header.votes]);
  const senders = account ? sendersOf(account) : [];
  const own = header.from.some((from) => senders.some((one) => one.address.toLowerCase() === from.address.toLowerCase()));
  const votes = useMemo(() => (own ? countVotes(mail, options, folders) : null), [own, mail, options, folders, rows]);
  if (options.length === 0 || !account) return null;

  // It opens as a mail you can still read and change; nothing leaves by itself.
  const vote = (option: string) => {
    const mine = [...header.to, ...header.cc].map((to) => senders.find((one) => one.address.toLowerCase() === to.address.toLowerCase())).find(Boolean);
    writeMail({
      account: account.id, from: mine ?? senders[0], to: header.replyTo.length > 0 ? header.replyTo : header.from,
      subject: `${option}: ${mail.subject}`, inReplyTo: header.messageId, references: `${header.references} ${header.messageId}`.trim(),
    });
  };

  return (
    <div className="notice">
      <span className="notice-text">{t(votes ? "voteResult" : "voteAsk")}</span>
      {votes
        ? options.map((option) => {
            const names = votes.get(option) ?? [];
            return <span key={option} className="vote">{`${option}: ${names.length}${names.length > 0 ? ` (${names.slice(0, 5).join(", ")}${names.length > 5 ? "…" : ""})` : ""}`}</span>;
          })
        : options.map((option) => <Button key={option} onClick={() => vote(option)}>{option}</Button>)}
    </div>
  );
}
