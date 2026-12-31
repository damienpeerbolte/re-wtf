// Voting by mail: the sender gives options, an answer is an ordinary mail with the option in front of the subject.
import {allMails, getMail} from "./mailbox";
import type {Folder, Mail} from "./types";

export function voteOptions(header: string): string[] {
  try {
    return header.split(";").map((option) => decodeURIComponent(option.trim())).filter(Boolean).slice(0, 10);
  } catch {
    return []; // not ours
  }
}

// Who chose what; only the last answer of everyone counts.
export function countVotes(mail: Mail, options: readonly string[], folders: readonly Folder[]): Map<string, string[]> {
  const kinds = new Map(folders.map((folder) => [folder.id, folder.kind]));
  const answers = new Map(options.map((option) => [`${option}: ${mail.subject}`.toLowerCase(), option]));
  const last = new Map<string, {date: number; option: string; name: string}>();
  for (const id of allMails()) {
    const other = getMail(id);
    const option = answers.get(other.subject.toLowerCase());
    if (option === undefined || other.account !== mail.account || other.date < mail.date) continue;
    if (["sent", "drafts", "trash", "junk"].includes(kinds.get(other.folder) ?? "")) continue;
    const who = other.address.toLowerCase();
    if ((last.get(who)?.date ?? 0) <= other.date) last.set(who, {date: other.date, option, name: other.from || other.address});
  }

  return new Map(options.map((option) => [option, [...last.values()].filter((vote) => vote.option === option).map((vote) => vote.name)]));
}
