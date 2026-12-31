import {useEffect, useRef, useState} from "react";
import {setFocus, type CrElement} from "@getcreact/creact";
import {isAddress, parseAddresses} from "../compose";
import {ask} from "../host";
import type {Address} from "../types";

type Props = {label: string; people: readonly Address[]; onChange: (people: Address[]) => void; autoFocus?: boolean};

const WAIT_MS = 80;

export default function Recipients({label, people, onChange, autoFocus}: Props) {
  const input = useRef<CrElement>(null);
  const [text, setText] = useState("");
  const [found, setFound] = useState<Address[]>([]);
  const [picked, setPicked] = useState(0);

  useEffect(() => {
    if (autoFocus) setFocus(input.current);
  }, []);

  useEffect(() => {
    setPicked(0);
    if (text.trim() === "") return setFound([]);
    let stale = false;
    const timer = setTimeout(() => {
      ask("people/suggest", {text}).then((next) => !stale && setFound(next.slice(0, 5)), () => undefined);
    }, WAIT_MS);

    return () => {
      stale = true;
      clearTimeout(timer);
    };
  }, [text]);

  const add = (extra: Address[]) => {
    const known = new Set(people.map((one) => one.address.toLowerCase()));
    onChange([...people, ...extra.filter((one) => !known.has(one.address.toLowerCase()))]);
    setText("");
    setFound([]);
  };
  // What is typed in full wins from a suggestion.
  const finish = () => {
    const typed = parseAddresses(text);
    if (typed.length === 0) return;
    add(found[picked] && !typed.every((one) => isAddress(one.address)) ? [found[picked]] : typed);
  };

  return (
    <div className="compose-row">
      <span className="compose-label">{label}</span>
      <div className="people">
        {people.map((one, at) => (
          <button key={one.address} className={`person${isAddress(one.address) ? "" : " person-wrong"}`} onClick={() => onChange(people.filter((_, other) => other !== at))}>
            <span>{`${one.name || one.address}  ×`}</span>
          </button>
        ))}
        <input
          ref={input}
          className="people-input"
          value={text}
          onChange={(event) => {
            const value = event.target.value ?? "";
            if (/[,;\n]\s*$/.test(value) || (/[,;\n]/.test(value) && value.includes("@"))) add(parseAddresses(value));
            else setText(value);
          }}
          onBlur={() => parseAddresses(text).every((one) => isAddress(one.address)) && finish()}
          onKeyDown={(event) => {
            if ((event.key === "Enter" && !event.ctrlKey) || (event.key === "Tab" && text.trim() !== "")) finish();
            else if (event.key === "ArrowDown" && found.length > 0) setPicked((picked + 1) % found.length);
            else if (event.key === "ArrowUp" && found.length > 0) setPicked((picked + found.length - 1) % found.length);
            else if (event.key === "Backspace" && text === "") onChange(people.slice(0, -1));
            else return;
            event.preventDefault();
          }}
        />
        {found.map((one, at) => (
          <button key={one.address} className={`person person-hint${at === picked ? " active" : ""}`} onClick={() => add([one])}>
            <span>{one.name ? `${one.name} <${one.address}>` : one.address}</span>
          </button>
        ))}
      </div>
    </div>
  );
}
