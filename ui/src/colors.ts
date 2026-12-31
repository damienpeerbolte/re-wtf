import type {Color} from "./types";

// Category colours. They stand out on every theme, also on the coloured row of the open mail.
export const COLORS: Record<Color, string> = {
  red: "#f23c3c", orange: "#f08019", green: "#23a455", teal: "#0f9f9a", blue: "#2f7df6", purple: "#9150f0", pink: "#ec4fa8", gray: "#85858c",
};

export const colorOf = (color: string): string => COLORS[color as Color] ?? COLORS.gray;

// Black or white, whichever reads best on a colour that a server or person picked.
export function ink(color = "#000000"): string {
  const [red, green, blue] = [1, 3, 5].map((at) => parseInt(color.slice(at, at + 2), 16) || 0) as [number, number, number];

  return red * 0.299 + green * 0.587 + blue * 0.114 > 130 ? "#0b0b0d" : "#ffffff";
}
