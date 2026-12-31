// Questions to the host from code outside React components.
import type {AppBridge, AppQueries} from "./bridge";
import type {Failure} from "./types";

let bridge: AppBridge;

export function connect(next: AppBridge): void {
  bridge = next;
}

export const ask = <Name extends keyof AppQueries>(name: Name, request: AppQueries[Name]["req"]): Promise<AppQueries[Name]["res"]> =>
  bridge.query(name, request);

// The host reports a failure as JSON in the error message.
export function failureOf(error: unknown): Failure {
  const message = error instanceof Error ? error.message : String(error);
  try {
    const failure = JSON.parse(message) as Failure;

    return typeof failure?.code === "string" ? failure : {code: "failed", detail: message};
  } catch {
    return {code: "failed", detail: message};
  }
}
