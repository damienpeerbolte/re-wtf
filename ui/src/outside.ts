// What is worth knowing about a sender before you trust the mail.
import {allMails, getMail} from "./mailbox";
import {getState} from "./store";
import type {Mail} from "./types";

const domainOf = (address: string) => address.slice(address.lastIndexOf("@") + 1).toLowerCase();

// With an address at one of these, everybody else is a stranger to your domain.
const PUBLIC = /^(gmail|googlemail|outlook|hotmail|live|msn|yahoo|icloud|me|proton|protonmail|gmx|ziggo|kpnmail|xs4all|planet|hetnet|home)\./;

export function isOutside(mail: Mail): boolean {
  const own = getState().accounts.find(({id}) => id === mail.account);
  const domain = own ? domainOf(own.config.address) : "";

  return domain !== "" && !PUBLIC.test(domain) && mail.address !== "" && domainOf(mail.address) !== domain;
}

export function isFirstMail(mail: Mail): boolean {
  const address = mail.address.toLowerCase();

  return address !== "" && !allMails().some((id) => id !== mail.id && getMail(id).address.toLowerCase() === address);
}
