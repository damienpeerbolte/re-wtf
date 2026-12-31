import {useState} from "react";
import Button from "./Button";

type Props<T> = {value: T; options: readonly (readonly [T, string])[]; onChange: (value: T) => void};

// Shows the choice; a click unfolds the others in place.
export default function Select<T>({value, options, onChange}: Props<T>) {
  const [open, setOpen] = useState(false);
  const chosen = options.find(([option]) => option === value);
  if (!open) return <Button onClick={() => setOpen(true)}>{`${chosen?.[1] ?? "?"} +`}</Button>;

  return (
    <div className="setting-options select-open">
      {options.map(([option, label], at) => (
        <Button
          key={at}
          active={option === value}
          onClick={() => {
            setOpen(false);
            onChange(option);
          }}
        >
          {label}
        </Button>
      ))}
    </div>
  );
}
