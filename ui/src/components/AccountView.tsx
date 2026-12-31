import {useEffect, useRef, useState, type ReactNode} from "react";
import type {AppQueries, SignedIn, TestResult} from "../bridge";
import {isAddress, parseAddresses} from "../compose";
import {ask, failureOf} from "../host";
import {errorKey, type TextKey} from "../i18n";
import {MICROSOFT_CLIENT} from "../registrations";
import {useText} from "../useText";
import {isInferred} from "../mailbox";
import {getState, removeAccount, saveAccount, setView, showFailure, showToast, useStore} from "../store";
import type {AccountConfig, Failure, Part, Security, Server, SignInProvider} from "../types";
import Button from "./Button";
import Options from "./Options";
import Field, {Row} from "./Field";

type Protocol = "imap" | "smtp";
type Check = Protocol | "dav"; // dav: calendar, contacts and tasks
type Failures = Partial<Record<Check, Failure>>;

const NEW: AccountConfig = {
  address: "",
  name: "",
  imap: {host: "", port: 993, security: "tls", user: ""},
  smtp: {host: "", port: 465, security: "tls", user: ""},
  days: 0,
  offlineDays: 30,
  pollMinutes: 0,
  paused: false,
  parts: ["calendar", "contacts", "tasks"],
};

const PORTS: Record<Protocol, Record<Security, number>> = {
  imap: {tls: 993, starttls: 143, none: 143},
  smtp: {tls: 465, starttls: 587, none: 25},
};

const HINTS: Record<string, TextKey> = {
  google: "googleHint", icloud: "appPasswordHint", yahoo: "appPasswordHint", fastmail: "appPasswordHint",
};

const CHECKS: Record<Check, TextKey> = {imap: "incoming", smtp: "outgoing", dav: "along"};
const PARTS: [Part, TextKey][] = [["calendar", "calendar"], ["contacts", "people"], ["tasks", "tasks"]];

const EXTRAS: [Part, TextKey, TextKey][] = [["recall", "recallPart", "recallHint"], ["rooms", "rooms", "roomsHint"]];

const isServer = ({host, port, user}: Server) => host !== "" && user !== "" && port > 0 && port < 65_536;
const sameLogin = (a: Server, b: Server) => a.host === b.host && a.port === b.port && a.user === b.user && a.security === b.security;

const POP_PORTS: Record<Security, number> = {tls: 995, starttls: 110, none: 110};

function ServerFields({protocol, server, onChange}: {protocol: Protocol; server: Server; onChange: (server: Server) => void}) {
  const t = useText();
  // An approved certificate belongs to one server only.
  const change = (next: Partial<Server>) => {
    if (!sameLogin(server, {...server, ...next})) onChange({...server, certificate: undefined, ...next});
  };

  const pop = protocol === "imap" && server.protocol === "pop3";
  const ports = pop ? POP_PORTS : PORTS[protocol];

  return (
    <div className="form-part">
      <span className="settings-sub">{t(protocol === "imap" ? "incoming" : "outgoing")}</span>
      {protocol === "imap" && (
        <Options<"imap" | "pop3">
          label={t("fetchWith")}
          value={pop ? "pop3" : "imap"}
          options={[["imap", "IMAP"], ["pop3", "POP3"]]}
          onChange={(kind) => {
            const next = kind === "pop3" ? POP_PORTS : PORTS.imap;
            onChange({...server, certificate: undefined, protocol: kind, port: next[server.security], leaveDays: kind === "pop3" ? 0 : undefined});
          }}
        />
      )}
      {pop && <span className="form-hint">{t("popHint")}</span>}
      {pop && (
        <Options
          label={t("leaveMail")}
          value={server.leaveDays ?? 0}
          options={[[0, t("leaveAlways")], [14, t("leaveTwoWeeks")], [-1, t("leaveNever")]]}
          onChange={(leaveDays) => onChange({...server, leaveDays})}
        />
      )}
      <Field label={t("server")} value={server.host} onChange={(host) => change({host: host.trim()})} />
      <Field label={t("port")} value={server.port > 0 ? String(server.port) : ""} onChange={(port) => change({port: Number(port.replace(/\D/g, "").slice(0, 5))})} />
      <Options<Security>
        label={t("security")}
        value={server.security}
        options={[["tls", t("secTls")], ["starttls", t("secStartTls")], ["none", t("secNone")]]}
        onChange={(security) => change({security, port: ports[security]})}
      />
      {server.security === "none" && <span className="form-hint">{t("noneHint")}</span>}
      <Field label={t("user")} value={server.user} onChange={(user) => change({user})} />
    </div>
  );
}

function Problem({check, failure, onTrust}: {check: Check; failure: Failure; onTrust: (certificate: string) => void}) {
  const t = useText();

  return (
    <div className="form-problem">
      <span className="form-problem-title">{`${t(CHECKS[check])}: ${t(errorKey(failure.code))}`}</span>
      {failure.detail && <span className="form-detail">{failure.detail}</span>}
      {failure.certificate && (
        <>
          <span>{t("trustAsk")}</span>
          <span className="form-detail">{failure.certificate}</span>
          <div className="setting-options"><Button kind="hot" onClick={() => onTrust(failure.certificate!)}>{t("trust")}</Button></div>
        </>
      )}
    </div>
  );
}

function Along({config, onChange, children}: {config: AccountConfig; onChange: (next: Partial<AccountConfig>) => void; children?: ReactNode}) {
  const t = useText();
  const parts = config.parts ?? [];
  const toggle = (part: Part) => onChange({parts: parts.includes(part) ? parts.filter((other) => other !== part) : [...parts, part]});

  return (
    <div className="form-part">
      <span className="settings-sub">{t("along")}</span>
      <Row label={t("alongWhat")}>
        <div className="setting-options">
          {PARTS.map(([part, text]) => <Button key={part} active={parts.includes(part)} onClick={() => toggle(part)}>{t(text)}</Button>)}
        </div>
      </Row>
      {config.signIn?.provider === "microsoft" && EXTRAS.map(([part, text, hint]) => (
        <Row key={part} label={t(text)}>
          <div className="setting-options" style={{alignItems: "center"}}>
            <Button active={!parts.includes(part)} onClick={() => parts.includes(part) && toggle(part)}>{t("off")}</Button>
            <Button active={parts.includes(part)} onClick={() => !parts.includes(part) && toggle(part)}>{t("on")}</Button>
            <span className="form-hint">{t(hint)}</span>
          </div>
        </Row>
      ))}
      {parts.length > 0 && children}
    </div>
  );
}

type Page = AppQueries["app/registration"]["req"]["page"];

// `open` is a page for the browser, `copy` a text to paste there.
const STEPS: Record<SignInProvider, {text: TextKey; open?: [Page, TextKey]; copy?: string}[]> = {
  microsoft: [
    {text: "stepEntra", open: ["microsoft", "openEntra"]},
    {text: "stepEntraWho"},
    {text: "stepEntraBack", copy: "http://localhost"},
    {text: "stepEntraId"},
  ],
  google: [
    {text: "stepGoogleServices", open: ["googleServices", "openGoogleServices"]},
    {text: "stepGoogleConsent", open: ["googleConsent", "openGoogleConsent"]},
    {text: "stepGoogleClient", open: ["googleClient", "openGoogleClient"]},
  ],
};

function Steps({provider}: {provider: SignInProvider}) {
  const t = useText();
  const [failed, setFailed] = useState(false);
  const [copied, setCopied] = useState(false);
  const visit = (page: Page) => {
    setFailed(false);
    ask("app/registration", {page}).catch(() => setFailed(true));
  };
  const copy = (text: string) => {
    navigator.clipboard.writeText(text).then(() => setCopied(true)).catch(() => setFailed(true));
  };

  return (
    <div className="steps">
      {STEPS[provider].map(({text, open, copy: value}, index) => (
        <div key={text} className="step">
          <span className="step-number">{String(index + 1)}</span>
          <div className="step-body">
            <span className="step-text">{t(text)}</span>
            {open && <div className="setting-options"><Button onClick={() => visit(open[0])}>{t(open[1])}</Button></div>}
            {value && <div className="setting-options"><Button onClick={() => copy(value)}>{`${t(copied ? "stepCopied" : "stepCopy")} ${value}`}</Button></div>}
          </div>
        </div>
      ))}
      {failed && <span className="form-hint form-warn">{t("errFailed")}</span>}
    </div>
  );
}

// Signing in happens in the browser, so this app never sees the password.
function SignIn({id, config, provider, signedIn, stale, onChange, onDone}: {
  id: number | null; config: AccountConfig; provider: SignInProvider; signedIn: SignedIn | null; stale: boolean;
  onChange: (next: Partial<AccountConfig>) => void; onDone: (result: SignedIn) => void;
}) {
  const t = useText();
  const [secret, setSecret] = useState("");
  const [waiting, setWaiting] = useState(false);
  const [failure, setFailure] = useState<Failure | null>(null);
  const open = useRef(true);
  const client = config.signIn?.client ?? "";
  const [steps, setSteps] = useState(client === "");
  const builtIn = provider === "microsoft" ? MICROSOFT_CLIENT : "";
  const [own, setOwn] = useState(builtIn === "" || client !== builtIn); // a registration of their own
  const known = id !== null && config.signIn !== undefined; // Google's secret is stored already

  // Leaving the form also ends the sign-in.
  useEffect(() => {
    open.current = true;

    return () => {
      open.current = false;
      ask("account/signin/cancel", undefined).catch(() => undefined);
    };
  }, []);

  const switchRegistration = () => {
    setFailure(null);
    setSteps(!own);
    setOwn(!own);
    onChange({signIn: {provider, client: own ? builtIn : ""}});
  };

  const start = async () => {
    setWaiting(true);
    setFailure(null);
    try {
      const result = await ask("account/signin", {id: id ?? undefined, config, secret, address: config.address.trim()});
      if (!open.current) return;
      setSecret("");
      onDone(result);
    } catch (error) {
      if (!open.current) return;
      const problem = failureOf(error);
      if (problem.code !== "cancelled") setFailure(problem);
    }
    setWaiting(false);
  };

  return (
    <div className="form-part">
      <span className="settings-sub">{t(provider === "google" ? "signInGoogle" : "signInMicrosoft")}</span>
      <span className="form-hint">{t(!own ? "signInHint" : provider === "google" ? "clientHintGoogle" : "clientHintMicrosoft")}</span>
      {own && (
        <>
          <div className="setting-options"><Button active={steps} onClick={() => setSteps(!steps)}>{t("stepsHow")}</Button></div>
          {steps && <Steps provider={provider} />}
          <Field label={t("clientId")} value={client} onChange={(next) => onChange({signIn: {provider, client: next.trim()}})} />
        </>
      )}
      {provider === "google" && <Field label={t("clientSecret")} secret value={secret} placeholder={known ? t("passwordKeep") : undefined} onChange={(next) => setSecret(next.trim())} />}
      {stale && <span className="form-hint form-warn">{t("signInAgain")}</span>}
      {signedIn && <span className="form-hint form-warn">{`${t("signedInAs")} ${signedIn.address}`}</span>}
      {waiting && <span className="form-hint">{t("signInWaiting")}</span>}
      {failure && (
        <div className="form-problem">
          <span className="form-problem-title">{t(errorKey(failure.code))}</span>
          {failure.detail && <span className="form-detail">{failure.detail}</span>}
        </div>
      )}
      <div className="setting-options">
        {waiting
          ? <Button onClick={() => void ask("account/signin/cancel", undefined)}>{t("cancel")}</Button>
          : <Button kind={signedIn ? "plain" : "main"} disabled={client === "" || (provider === "google" && !known && secret === "")} onClick={() => void start()}>{t("signIn")}</Button>}
        {builtIn !== "" && !waiting && <Button onClick={switchRegistration}>{t(own ? "builtInClient" : "ownClient")}</Button>}
      </div>
    </div>
  );
}

function Removal({id}: {id: number}) {
  const t = useText();
  const [asking, setAsking] = useState(false);
  const remove = async () => {
    await removeAccount(id);
    if (getState().accounts.length > 0) setView("settings");
    showToast("accountRemoved");
  };

  if (!asking) return <div className="setting-options"><Button kind="hot" onClick={() => setAsking(true)}>{t("remove")}</Button></div>;

  return (
    <div className="form-problem">
      <span>{t("removeAsk")}</span>
      <div className="setting-options">
        <Button onClick={() => setAsking(false)}>{t("cancel")}</Button>
        <Button kind="hot" onClick={() => void remove()}>{t("removeYes")}</Button>
      </div>
    </div>
  );
}

// Adds an account, or edits the one with this id.
export default function AccountView({id}: {id: number | null}) {
  const t = useText();
  const stored = useStore((state) => state.accounts.find((account) => account.id === id)?.config);
  const first = useStore((state) => state.accounts.length === 0);
  const sorted = useStore((state) => state.revision >= 0 && id !== null && isInferred(id));
  const [config, setConfig] = useState(stored ?? NEW);
  const [behalf, setBehalf] = useState((stored?.behalf ?? []).map((one) => (one.name ? `${one.name} <${one.address}>` : one.address)).join(", "));
  const [shared, setShared] = useState(stored?.signIn?.provider === "microsoft" && stored.address !== stored.smtp.user ? stored.address : "");
  const [aliases, setAliases] = useState((stored?.aliases ?? []).map((one) => (one.name ? `${one.name} <${one.address}>` : one.address)).join(", "));
  // Added to what is here already; nothing goes away.
  const fromGmail = async () => {
    try {
      const {items} = await ask("planner/senders", {account: id!});
      const have = parseAddresses(aliases);
      const more = items.filter((one) => !have.some((other) => other.address.toLowerCase() === one.id.toLowerCase()));
      const next = [...have, ...more.map((one) => ({name: one.name, address: one.id}))];
      setAliases(next.map((one) => (one.name ? `${one.name} <${one.address}>` : one.address)).join(", "));
      change({aliases: next.filter((one) => isAddress(one.address))});
      if (items.length === 0) showToast("noAliases");
    } catch (error) {
      showFailure(error);
    }
  };
  const snippets = useStore((state) => state.snippets);
  const signatures: [number, string][] = [[0, t("none")], ...snippets.filter((one) => one.kind === "signature").map((one): [number, string] => [one.id, one.name])];
  const [step, setStep] = useState<"address" | "servers">(id === null ? "address" : "servers");
  const [provider, setProvider] = useState<string>(stored?.signIn?.provider ?? "");
  const [signedIn, setSignedIn] = useState<SignedIn | null>(null); // in this form
  const [ownDav, setOwnDav] = useState(Boolean(stored?.davUser)); // calendar and contacts have their own login
  const [davPassword, setDavPassword] = useState("");
  const [found, setFound] = useState<boolean | null>(null); // null: not looked up
  const [password, setPassword] = useState("");
  const [smtpPassword, setSmtpPassword] = useState("");
  const [samePassword, setSamePassword] = useState(true);
  const [busy, setBusy] = useState<TextKey | null>(null);
  const [failures, setFailures] = useState<Failures>({});

  const change = (next: Partial<AccountConfig>) => {
    setConfig({...config, ...next});
    setFailures({});
  };
  const address = config.address.trim();
  const parts = config.parts ?? [];

  // Another account may already use a registration at Microsoft or Google.
  const chooseSignIn = (service: SignInProvider) => {
    const client = getState().accounts.find((account) => account.config.signIn?.provider === service)?.config.signIn?.client
      || (service === "microsoft" ? MICROSOFT_CLIENT : "");
    change({address, signIn: {provider: service, client}});
  };

  const byHand = () => {
    setConfig({...config, imap: {...config.imap, user: address}, smtp: {...config.smtp, user: address}});
    setProvider("");
    setStep("servers");
  };

  const discover = async () => {
    if (!isAddress(address) || busy) return;
    setBusy("finding");
    try {
      const result = await ask("account/discover", {address});
      setProvider(result.provider);
      setFound(result.found);
      const filled = (server: Server, spare: Server) => (server.host ? {...server, user: server.user || address} : {...spare, user: address});
      if (result.provider === "microsoft") chooseSignIn("microsoft");
      else {
        const imap = filled(result.imap, config.imap);
        // Google's calendar needs the browser sign-in, and its mail server leaves this question hanging.
        const none = {caldav: "", carddav: ""};
        const dav = result.provider === "google" ? none : await ask("account/dav", {address, host: imap.host}).catch(() => none);
        setConfig({...config, address, signIn: undefined, imap, smtp: filled(result.smtp, config.smtp), ...dav});
      }
      setStep("servers");
    } catch {
      setFound(false);
      byHand();
    }
    setBusy(null);
  };

  // The host prefers a password of its own for the calendar, so it gets every new one.
  const secrets = () => (config.signIn
    ? {password: "", smtpPassword: "", davPassword: "", signIn: signedIn?.handle ?? ""}
    : {password, smtpPassword: samePassword ? "" : smtpPassword, davPassword: ownDav ? davPassword : password, signIn: ""});

  const save = async (checked: AccountConfig) => {
    await saveAccount(id, checked, secrets());
    setPassword("");
    setSmtpPassword("");
    setDavPassword("");
    setView(id === null ? "mail" : "settings");
    showToast("accountSaved");
  };

  // The stored password may only go to the server it was given for.
  const moved = stored !== undefined && (!sameLogin(stored.imap, config.imap) || !sameLogin(stored.smtp, config.smtp));
  const hasDav = !config.signIn && parts.length > 0 && Boolean(config.caldav || config.carddav);
  const davMoved = hasDav && (id === null || (["caldav", "carddav", "davUser"] as const).some((key) => (stored?.[key] ?? "") !== (config[key] ?? "")));
  const switched = Boolean(stored?.signIn) !== Boolean(config.signIn);
  const needsPassword = !config.signIn && (id === null || moved || switched || (davMoved && !ownDav));
  // What you allowed in the browser covers only the parts chosen then.
  const stale = Boolean(config.signIn && stored?.signIn && !signedIn) &&
    (stored?.signIn?.client !== config.signIn?.client || parts.some((part) => !stored?.parts?.includes(part)));
  const complete = isAddress(address) && isServer(config.imap) && isServer(config.smtp) && (config.signIn
    ? signedIn !== null || (!switched && id !== null && !stale)
    : (!needsPassword || password !== "") && (samePassword || smtpPassword !== "") &&
      (!hasDav || !ownDav || (Boolean(config.davUser) && (!davMoved || davPassword !== ""))));
  const needsTest = signedIn !== null || needsPassword || davMoved || davPassword !== "" || stored?.davCertificate !== config.davCertificate || password !== "" || smtpPassword !== "" ||
    stored?.imap.certificate !== config.imap.certificate || stored?.smtp.certificate !== config.smtp.certificate;

  const submit = async (next = config, anyway = false) => {
    if (!complete || busy) return;
    const checked = {...next, address, name: next.name.trim()};
    setBusy("testing");
    setFailures({});
    try {
      if (needsTest || next !== config) {
        const result = await ask("account/test", {id: id ?? undefined, config: checked, ...secrets()});
        const problem = (outcome: TestResult) => (outcome.ok ? undefined : outcome);
        const next = {imap: problem(result.imap), smtp: problem(result.smtp), dav: problem(result.dav)};
        if (next.imap || ((next.smtp || next.dav) && !anyway)) {
          setFailures(next);
          setBusy(null);

          return;
        }
      }
      await save(checked);
    } catch (error) {
      setFailures({imap: failureOf(error)});
      setBusy(null);
    }
  };

  const trust = (protocol: Protocol) => (certificate: string) => {
    const next = {...config, [protocol]: {...config[protocol], certificate}};
    setConfig(next);
    void submit(next);
  };

  const trustDav = (davCertificate: string) => {
    const next = {...config, davCertificate};
    setConfig(next);
    void submit(next);
  };

  const signedInAs = (result: SignedIn) => {
    setShared("");
    setSignedIn(result);
    setFailures({});
    setConfig((now) => ({
      ...now, address: result.address, name: now.name || result.name,
      imap: {...result.imap, user: result.imap.user || result.address}, smtp: {...result.smtp, user: result.smtp.user || result.address},
      caldav: undefined, carddav: undefined, davUser: undefined, davCertificate: undefined,
    }));
  };

  // An approved certificate belongs to one server only.
  const changeDav = (next: Partial<AccountConfig>) => change({davCertificate: undefined, ...next});

  const findDav = async () => {
    setBusy("finding");
    try {
      const found = await ask("account/dav", {address, host: config.imap.host});
      if (found.caldav || found.carddav) changeDav(found);
      else showToast("davNotFound");
    } catch (error) {
      setFailures({dav: failureOf(error)});
    }
    setBusy(null);
  };

  const pause = async () => {
    if (!stored || id === null) return;
    try {
      await saveAccount(id, {...stored, paused: !stored.paused});
      setConfig({...config, paused: !stored.paused});
    } catch (error) {
      setFailures({imap: failureOf(error)});
    }
  };

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t(id !== null ? "editAccount" : first ? "welcome" : "addAccount")}</span>
        {!first && <Button keys="Esc" onClick={() => setView("settings")}>{t("back")}</Button>}
      </div>
      <span className="form-promise">{t("promise")}</span>

      <div className="form-part">
        <Field label={t("address")} value={config.address} autoFocus={id === null} onEnter={step === "address" ? () => void discover() : undefined} onChange={(next) => {
          change({address: next});
          setProvider("");
        }} />
        <Field label={t("yourName")} value={config.name} onEnter={step === "address" ? () => void discover() : undefined} onChange={(name) => change({name})} />
      </div>

      {step === "address" && (
        <div className="setting-options">
          <Button kind="main" disabled={!isAddress(address) || busy !== null} onClick={() => void discover()}>{t(busy ?? "findServers")}</Button>
          <Button disabled={!isAddress(address) || busy !== null} onClick={byHand}>{t("byHand")}</Button>
        </div>
      )}

      {step === "servers" && (
        <>
          {provider === "google" && (
            <Options label={t("signInHow")} value={config.signIn !== undefined} options={[[false, t("appPassword")], [true, t("signInGoogle")]]} onChange={(browser) => {
              setSignedIn(null);
              if (browser) chooseSignIn("google");
              else change({signIn: undefined});
            }} />
          )}
          {config.signIn && (
            <>
              <Along config={config} onChange={(next) => {
                setSignedIn(null);
                change(next);
              }} />
              <SignIn id={switched ? null : id} config={config} provider={config.signIn.provider} signedIn={signedIn} stale={stale} onDone={signedInAs} onChange={(next) => {
                setSignedIn(null);
                change(next);
              }} />
              {config.signIn.provider === "microsoft" && config.smtp.user && (
                <div className="form-part">
                  <Field label={t("sharedMailbox")} value={shared} placeholder="info@example.org" onChange={(text) => {
                    const other = text.trim();
                    setShared(other);
                    // The person signs in, the mailbox is somebody else's; the calendar would still be the person's.
                    change({address: other || config.smtp.user, imap: {...config.imap, user: other || config.smtp.user}, ...(other ? {parts: []} : {})});
                  }} />
                  <span className="form-hint">{t("sharedMailboxHint")}</span>
                </div>
              )}
            </>
          )}

          {!config.signIn && (
            <>
              {found !== null && <span className="form-hint">{t(found ? "serversFound" : "serversNotFound")}</span>}
              <ServerFields protocol="imap" server={config.imap} onChange={(imap) => change({imap})} />
              <ServerFields protocol="smtp" server={config.smtp} onChange={(smtp) => change({smtp})} />

              <div className="form-part">
                <span className="settings-sub">{t("password")}</span>
                {HINTS[provider] && <span className="form-hint form-warn">{t(HINTS[provider])}</span>}
                {moved && <span className="form-hint form-warn">{t("passwordAgain")}</span>}
                <Field
                  label={t("password")}
                  secret
                  value={password}
                  placeholder={needsPassword ? undefined : t("passwordKeep")}
                  onEnter={() => void submit()}
                  onChange={(next) => {
                    setPassword(next);
                    setFailures({});
                  }}
                />
                <Options label={t("samePassword")} value={samePassword} options={[[true, t("yes")], [false, t("no")]]} onChange={setSamePassword} />
                {!samePassword && <Field label={t("smtpPassword")} secret value={smtpPassword} onEnter={() => void submit()} onChange={setSmtpPassword} />}
              </div>

              <Along config={config} onChange={change}>
                <span className="form-hint">{t("davHint")}</span>
                <Field label={t("davCalendar")} value={config.caldav ?? ""} placeholder="https://" onChange={(caldav) => changeDav({caldav: caldav.trim()})} />
                <Field label={t("davContacts")} value={config.carddav ?? ""} placeholder="https://" onChange={(carddav) => changeDav({carddav: carddav.trim()})} />
                <div className="setting-options"><Button disabled={busy !== null || !isAddress(address)} onClick={() => void findDav()}>{t("findDav")}</Button></div>
                {davMoved && !ownDav && id !== null && password === "" && <span className="form-hint form-warn">{t("passwordAgain")}</span>}
                <Options label={t("davSame")} value={!ownDav} options={[[true, t("yes")], [false, t("no")]]} onChange={(same) => {
                  setOwnDav(!same);
                  setDavPassword("");
                  changeDav({davUser: undefined});
                }} />
                {ownDav && <Field label={t("user")} value={config.davUser ?? ""} onChange={(davUser) => changeDav({davUser: davUser.trim()})} />}
                {ownDav && <Field label={t("password")} secret value={davPassword} placeholder={davMoved ? undefined : t("passwordKeep")} onEnter={() => void submit()} onChange={setDavPassword} />}
              </Along>
            </>
          )}

          <div className="form-part">
            <span className="settings-sub">{t("writing")}</span>
            <Field label={t("replyTo")} value={config.replyTo ?? ""} placeholder={config.address} onChange={(replyTo) => change({replyTo: replyTo.trim()})} />
            <Field label={t("aliases")} value={aliases} placeholder={t("aliasesHint")} onChange={(text) => {
              setAliases(text);
              change({aliases: parseAddresses(text).filter((one) => isAddress(one.address))});
            }} />
            {id !== null && config.signIn?.provider === "google" && (
              <div className="setting-options">
                <Button onClick={() => void fromGmail()}>{t("aliasesGmail")}</Button>
              </div>
            )}
            <Field label={t("behalf")} value={behalf} placeholder={t("aliasesHint")} onChange={(text) => {
              setBehalf(text);
              change({behalf: parseAddresses(text).filter((one) => isAddress(one.address))});
            }} />
            <span className="form-hint">{t("behalfHint")}</span>
            {signatures.length > 1 && <Options label={t("signatureNew")} value={config.signature ?? 0} options={signatures} onChange={(signature) => change({signature})} />}
            {signatures.length > 1 && <Options label={t("signatureReply")} value={config.signatureReply ?? 0} options={signatures} onChange={(signatureReply) => change({signatureReply})} />}
            {signatures.length === 1 && <span className="form-hint">{t("signatureHint")}</span>}
          </div>

          <div className="form-part">
            <span className="settings-sub">{t("mails")}</span>
            <Options label={t("period")} value={config.days} options={[[0, t("everything")], [365, t("year")], [90, t("quarter")], [30, t("month")]]} onChange={(days) => change({days})} />
            <Options label={t("offlineCopy")} value={config.offlineDays} options={[[36_500, t("everything")], [365, t("year")], [30, t("month")], [0, t("off")]]} onChange={(offlineDays) => change({offlineDays})} />
            <Options label={t("checkEvery")} value={config.pollMinutes} options={[[0, t("instantly")], [5, t("every5")], [15, t("every15")], [60, t("every60")]]} onChange={(pollMinutes) => change({pollMinutes})} />
            {config.signIn?.provider === "microsoft" && (
              <>
                <Options label={t("focusedInbox")} value={config.focusedInbox} options={[[undefined, t("automatic")], [true, t("on")], [false, t("off")]]} onChange={(focusedInbox) => change({focusedInbox})} />
                <span className="form-hint">{t(id !== null && !sorted && config.imap.user === config.smtp.user ? "focusedSignIn" : "focusedHint")}</span>
              </>
            )}
          </div>

          {failures.imap && <Problem check="imap" failure={failures.imap} onTrust={trust("imap")} />}
          {failures.smtp && <Problem check="smtp" failure={failures.smtp} onTrust={trust("smtp")} />}
          {failures.dav && <Problem check="dav" failure={failures.dav} onTrust={trustDav} />}
          <div className="setting-options">
            <Button kind="main" disabled={!complete || busy !== null} onClick={() => void submit()}>{t(busy ?? (needsTest ? "testAndSave" : "save"))}</Button>
            {(failures.smtp || failures.dav) && !failures.imap && <Button disabled={busy !== null} onClick={() => void submit(config, true)}>{t("saveAnyway")}</Button>}
            {stored && <Button disabled={busy !== null} onClick={() => void pause()}>{t(stored.paused ? "resume" : "pause")}</Button>}
          </div>
          {id !== null && <Removal id={id} />}
        </>
      )}
    </div>
  );
}
