const PATHS = {
  flag: "M3 1v14M3 2h10l-3 4 3 4H3",
  clip: "M11 4v7a3 3 0 0 1-6 0V3.500a2 2 0 0 1 4 0V11",
  minimize: "M2 8h12",
  maximize: "M3 3h10v10H3z",
  restore: "M5 5V2h9v9h-3M2 5h9v9H2z",
  close: "M3 3l10 10M13 3L3 13",
  warn: "M8 1.500L15 14H1zM8 6v4M8 11v1.500",
  pin: "M5 1h6M6 1v6l-3 3h10l-3-3V1M8 10v5",
};

export default function Icon({name}: {name: keyof typeof PATHS}) {
  return (
    <svg className={`icon icon-${name}`} width={14} height={14} viewBox="0 0 16 16">
      <path d={PATHS[name]} fill="none" stroke="currentColor" strokeWidth={2} />
    </svg>
  );
}
