import {themes, type ThemeId} from "./themes";
import type {MailBody} from "./types";

const escapeHtml = (text: string) => text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");

// Text that is lined up with spaces only makes sense in a fixed-width font.
const isAligned = (text: string) => / {3,}/.test(text);

// HTML mail is shown as the sender made it. Plain text follows the theme.
export function mailHtml(body: MailBody, themeId: ThemeId): string {
  if (body.html) return body.html;

  const theme = themes[themeId];
  const font = isAligned(body.text) ? "14px/1.7 'Cascadia Mono',Consolas,monospace" : "16px/1.65 'Segoe UI',sans-serif";

  return `<html><head><style>
html{background:${theme.bg};color:${theme.text};scrollbar-color:${theme.line} ${theme.bg}}
body{margin:0;padding:28px 32px;max-width:72ch;font:${font};white-space:pre-wrap;overflow-wrap:anywhere}
::selection{background:${theme.main};color:${theme.onMain}}
</style></head><body>${escapeHtml(body.text)}</body></html>`;
}
