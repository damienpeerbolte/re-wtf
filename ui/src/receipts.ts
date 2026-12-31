import {ask} from "./host";
import {getMail, hasMail} from "./mailbox";
import type {Mail, Receipt} from "./types";

// The host looks at a few mails per question, so the rest of the app keeps working in between.
export async function findReceipts(gone: () => boolean): Promise<Receipt[]> {
  while (!gone() && (await ask("receipts/scan", undefined)).more);

  return gone() ? [] : (await ask("receipts/load", undefined)).receipts;
}

export type ReceiptRow = Receipt & {of: Mail};

export const withMail = (receipts: Receipt[]): ReceiptRow[] =>
  receipts.filter(({mail}) => hasMail(mail)).map((receipt) => ({...receipt, of: getMail(receipt.mail)}));

export const yearsOf = (rows: ReceiptRow[]): number[] => [...new Set(rows.map(({of}) => new Date(of.date).getFullYear()))].sort((a, b) => b - a);

const SIGNS: Record<string, string> = {EUR: "€", USD: "$", GBP: "£"};

// 123456 → "1.234,56" in Dutch and "1,234.56" in English
export function amountText(cents: number, currency: string, comma: boolean): string {
  const whole = String(Math.floor(cents / 100)).replace(/\B(?=(\d{3})+$)/g, comma ? "." : ",");

  return `${SIGNS[currency] ?? currency} ${whole}${comma ? "," : "."}${String(cents % 100).padStart(2, "0")}`;
}

// "1.234,56", "1,234.56" or "12" → cents; null when it is not an amount
export function parseAmount(text: string): number | null {
  const clean = text.replace(/[\s€$£]/g, "");
  if (!/^\d[\d.,]*$/.test(clean)) return null;
  const parts = /^(.*?)(?:[.,](\d{1,2}))?$/.exec(clean)!;
  const cents = Number(parts[1]!.replace(/[.,]/g, "")) * 100 + Number((parts[2] ?? "").padEnd(2, "0"));

  return cents < 1e12 ? cents : null;
}

export function totals(rows: ReceiptRow[]): [string, number][] {
  const sums = new Map<string, number>();
  // Suspicious mail is likely to ask for money nobody owes.
  for (const {cents, currency, of} of rows) if (cents >= 0 && of.signals === "") sums.set(currency, (sums.get(currency) ?? 0) + cents);

  return [...sums].sort((a, b) => b[1] - a[1]);
}

// Excel runs a cell that starts with one of these as a formula, and the text comes from strangers.
const cell = (text: string) => `"${(/^[\s]*[=+\-@]/.test(text) ? `'${text}` : text).replace(/[\r\n\t]+/g, " ").replace(/"/g, '""')}"`;

const two = (value: number) => String(value).padStart(2, "0");

// "sep=" tells Excel how to split the line, whatever country the computer is set to.
export function csvOf(rows: ReceiptRow[], heads: string[], kindName: (kind: Receipt["kind"]) => string, comma: boolean): string {
  const lines = rows.map(({of, kind, cents, currency}) => {
    const date = new Date(of.date);
    const amount = cents < 0 ? "" : (cents / 100).toFixed(2).replace(".", comma ? "," : ".");

    return [`${date.getFullYear()}-${two(date.getMonth() + 1)}-${two(date.getDate())}`, cell(kindName(kind)), cell(of.from), cell(of.address), cell(of.subject), amount, currency].join(";");
  });

  return `\uFEFFsep=;\r\n${[heads.map(cell).join(";"), ...lines].join("\r\n")}\r\n`;
}

