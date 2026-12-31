// How absurd is a mail? Worked out here on the computer from the words alone, nothing leaves it.
import type {TextKey} from "./i18n";

export type Reason = {text: TextKey; count: number}; // count 0: nothing to count
export type Wtf = {score: number; reasons: Reason[]}; // 0 to 100, the worst reason first
type Input = {subject: string; text: string; people?: number; files?: string[]};

export const WTF_LOUD = 40; // from here on the list shows it too
const MAX_TEXT = 20_000; // characters; a longer mail has made its point by then

const URGENT = /(?<![\p{L}\d])(urgent|asap|dringend|spoed|zsm|z\.s\.m|immediately|per direct|top priority|hoogste prioriteit)(?![\p{L}\d])/giu;
const QUICK = /quick (question|call|favou?r|one)|(kort|snel|klein)e? vraagje|(korte|snelle) vraag|even snel/i;
const PASSIVE = /per my (last|previous) e?-?mail|as (previously|already) (stated|mentioned)|just a (friendly|gentle) reminder|friendly reminder|not sure if you saw|zoals (eerder|reeds|al) (gemeld|aangegeven|vermeld|besproken)|vriendelijke herinnering|wellicht (is|heb).{0,30}(ontgaan|gemist)/gi;
const JARGON = /circle back|touch base|low-hanging fruit|synerg(y|ies|ie|ieën)|move the needle|deep dive|think outside the box|take this offline|boil the ocean|moving forward|going forward|bandwidth|paradigm shift|laaghangend fruit|korte klap|helikopterview|stip op de horizon|terugkoppel\w*|kortsluiten|aanvliegroute|meenemen in|doorpakken|uitrollen|draagvlak/gi;
const PREFIX = /(?:^|\s|:)(re|fw|fwd|antw|doorst|aw|wg)\s*(\[\d+\])?\s*:/gi;
const FINAL = /(final|definitief|def)[^a-z].*(final|definitief|v\d|\(\d\)|echt|really|new|nieuw)/i;
// Where the mail of somebody else starts: its absurdity is not the sender's fault.
const QUOTE = /^\s*>|^\s*-{3,}\s*(original message|oorspronkelijk bericht|forwarded message|doorgestuurd bericht)|(^|\s)(on|op) [^\n]{6,120} (wrote|schreef)[^\n]{0,80}:|^\s*(from|van): .+$/im;

const count = (text: string, pattern: RegExp) => text.match(pattern)?.length ?? 0;

export function wtf({subject, text, people = 0, files = []}: Input): Wtf {
  const all = text.slice(0, MAX_TEXT);
  const quote = all.search(QUOTE);
  const own = quote >= 0 ? all.slice(0, quote) : all;
  // An address on the web is not shouting, whatever is in it.
  const said = `${subject}\n${own}`.replace(/(https?:\/\/|www\.)\S+/gi, " ");
  const words = count(own, /\S+/g);
  const found: (Reason & {points: number})[] = [];
  const add = (name: TextKey, points: number, amount = 0) => {
    if (points > 0) found.push({text: name, points, count: amount});
  };

  const urgent = count(said, URGENT);
  const loud = count(said, /(?<![\p{L}\d])\p{Lu}{4,}(?![\p{L}\d])/gu);
  const marks = (said.match(/[!?]{2,}/g) ?? []).reduce((sum, run) => sum + run.length, 0);
  const passive = count(said, PASSIVE);
  const jargon = count(said, JARGON);
  const prefixes = count(subject, PREFIX);
  const emoji = count(said, /\p{Extended_Pictographic}/gu);

  add("wtfUrgent", urgent && Math.min(25, 10 + urgent * 5), urgent);
  add("wtfCaps", loud >= 3 ? Math.min(25, loud * 5) : 0, loud); // one or two may be an abbreviation
  add("wtfMarks", marks && Math.min(25, marks * 4), marks);
  add("wtfPeople", people > 20 ? 25 : people > 10 ? 15 : 0, people);
  add("wtfQuick", QUICK.test(said) && words > 150 ? 30 : 0, words);
  add("wtfPassive", passive && Math.min(30, 10 + passive * 10), passive);
  add("wtfJargon", jargon >= 2 ? Math.min(30, jargon * 7) : 0, jargon);
  add("wtfLong", words > 600 ? 15 : 0, words);
  add("wtfPrefixes", prefixes >= 3 ? Math.min(20, prefixes * 5) : 0, prefixes);
  add("wtfEmoji", emoji >= 4 ? Math.min(15, emoji * 2) : 0, emoji);
  add("wtfFinal", files.some((name) => FINAL.test(name)) ? 15 : 0);

  found.sort((a, b) => b.points - a.points);

  return {
    score: Math.min(100, found.reduce((sum, {points}) => sum + points, 0)),
    reasons: found.map(({text: name, count: amount}) => ({text: name, count: amount})),
  };
}

export const verdictOf = (score: number): TextKey =>
  score < 10 ? "wtfNone" : score < WTF_LOUD ? "wtfSome" : score < 75 ? "wtfMuch" : "wtfMax";
