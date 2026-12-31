import {setFocus, type CrElement} from "@getcreact/creact";
import {useEffect, useRef, type ReactNode} from "react";

type Props = {
  label: string;
  value: string;
  onChange: (value: string) => void;
  onEnter?: () => void;
  placeholder?: string;
  secret?: boolean;
  autoFocus?: boolean;
};

export function Row({label, children}: {label: string; children: ReactNode}) {
  return (
    <div className="field">
      <span className="field-label">{label}</span>
      {children}
    </div>
  );
}

export default function Field({label, value, onChange, onEnter, placeholder, secret, autoFocus}: Props) {
  const input = useRef<CrElement>(null);
  useEffect(() => {
    if (autoFocus) setFocus(input.current);
  }, []);

  return (
    <Row label={label}>
      <input
        className="field-input"
        ref={input}
        type={secret ? "password" : "text"}
        value={value}
        placeholder={placeholder}
        onChange={(event) => onChange(event.target.value ?? "")}
        onKeyDown={(event) => {
          if (event.key === "Enter" && onEnter) {
            onEnter();
            event.preventDefault();
          }
        }}
      />
    </Row>
  );
}
