import en from "./languages/en";
import nl from "./languages/nl";

export type Tone = "raw" | "clean";

// A pair is [raw, clean]: the clean one is for when someone is looking over your shoulder.
export type Text = string | readonly [raw: string, clean: string];
export type TextKey = keyof typeof en.texts;

export type Language = {
  name: string; // in the language itself, as shown in Settings
  days: string[]; // short names, Sunday first
  months: string[];
  thousands: string;
  texts: Partial<Record<TextKey, Text>>; // a missing text falls back to English
};

// To add a language: create a file next to these two and list it here. Settings picks it up.
export const languages = {en, nl} satisfies Record<string, Language>;
export type Lang = keyof typeof languages;
export const DEFAULT_LANG: Lang = "en";

export const language = (lang: Lang): Language => languages[lang] ?? en; // saved settings can name a removed one

export type Translate = (key: TextKey) => string;

export function translator(lang: Lang, tone: Tone): Translate {
  const {texts} = language(lang);

  return (key) => {
    const text: Text = texts[key] ?? en.texts[key];

    return typeof text === "string" ? text : text[tone === "raw" ? 0 : 1];
  };
}

const ERRORS: Record<string, TextKey> = {
  certificate: "errCertificate", closed: "errClosed", gone: "errGone", insecure: "errInsecure", login: "errLogin", offline: "errOffline",
  host: "errHost", denied: "errDenied", cancelled: "errCancelled", client: "errClient", refused: "errRefused",
  paused: "errPaused", protocol: "errProtocol", server: "errServer", timeout: "errTimeout", dangerous: "errDangerous",
  noProgram: "errNoProgram", disk: "errDisk", name: "errName", exists: "errExists", system: "errSystem", notrash: "errNoTrash",
  late: "errLate", recipient: "errRecipient", sender: "errSender", tooLarge: "errTooLarge", unwanted: "errUnwanted",
  noKey: "errNoKey", noCertificate: "errNoCertificate", bcc: "errBcc", noVoice: "errNoVoice",
  unsure: "errUnsure", busy: "errBusy", nofolder: "errNoFolder", changed: "errChanged", format: "errFormat",
  "pst.format": "errPstFormat", "pst.protected": "errPstFormat", "pst.damaged": "errPstDamaged", "pst.disk": "errDisk",
};

// The text for an error code from the host.
export const errorKey = (code: string): TextKey => ERRORS[code] ?? "errFailed";

const two = (value: number) => String(value).padStart(2, "0");
const DAY = 86_400_000;

export const startOfDay = (time: number) => new Date(time).setHours(0, 0, 0, 0);
export const daysAgo = (time: number) => Math.round((startOfDay(Date.now()) - startOfDay(time)) / DAY);
export const clock = (time: number) => `${two(new Date(time).getHours())}:${two(new Date(time).getMinutes())}`;
export const monthLabel = (time: number, lang: Lang) => `${language(lang).months[new Date(time).getMonth()]} ${new Date(time).getFullYear()}`;

export function dayLabel(time: number, lang: Lang): string {
  const date = new Date(time);

  return `${language(lang).days[date.getDay()]} ${date.getDate()} ${monthLabel(time, lang)}`;
}

export function shortDate(time: number, lang: Lang): string {
  const date = new Date(time);
  const age = daysAgo(time);
  if (age <= 0) return clock(time);
  if (age < 7) return `${language(lang).days[date.getDay()]} ${clock(time)}`;

  return `${two(date.getDate())}-${two(date.getMonth() + 1)}-${date.getFullYear()}`;
}

export function longDate(time: number, lang: Lang): string {
  const date = new Date(time);

  return `${language(lang).days[date.getDay()]} ${date.getDate()} ${language(lang).months[date.getMonth()]} ${date.getFullYear()} ${clock(time)}`;
}

export const formatCount = (value: number, lang: Lang) =>
  String(value).replace(/\B(?=(\d{3})+$)/g, language(lang).thousands);
