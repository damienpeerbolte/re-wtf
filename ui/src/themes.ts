export type ThemeId = "acid" | "blackout" | "pink" | "light";

// main is a fill colour with onMain text on it; accent is the version that is readable as text.
type Theme = Record<
  "bg" | "panel" | "raise" | "line" | "text" | "dim" | "main" | "onMain" | "accent" | "hot" | "onHot" | "cool",
  string
>;

export const themes: Record<ThemeId, Theme> = {
  acid: {
    bg: "#08080a", panel: "#101013", raise: "#1b1b20", line: "#34343c", text: "#f3f3ea", dim: "#9a9a94",
    main: "#e1ff00", onMain: "#08080a", accent: "#e1ff00", hot: "#ff1f7a", onHot: "#08080a", cool: "#19e3ff",
  },
  blackout: {
    bg: "#000000", panel: "#000000", raise: "#171717", line: "#3d3d3d", text: "#ffffff", dim: "#a0a0a0",
    main: "#ffffff", onMain: "#000000", accent: "#ffffff", hot: "#ff4040", onHot: "#000000", cool: "#9fd8ff",
  },
  pink: {
    bg: "#12030c", panel: "#1b0513", raise: "#2d0a20", line: "#5a1a42", text: "#ffeaf5", dim: "#c58fae",
    main: "#ff3d9a", onMain: "#12030c", accent: "#ff6db4", hot: "#d4ff1f", onHot: "#12030c", cool: "#5cf2e3",
  },
  light: {
    bg: "#e9e9e2", panel: "#f6f6f1", raise: "#dcdcd2", line: "#a9a99e", text: "#0b0b0c", dim: "#57574f",
    main: "#dcff00", onMain: "#0b0b0c", accent: "#0b0b0c", hot: "#c9004f", onHot: "#ffffff", cool: "#00617a",
  },
};
