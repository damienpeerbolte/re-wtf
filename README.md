<p align="center">
  <img src="assets/banner.svg" alt="RE:WTF. Finally, an honest subject line." width="100%">
</p>

<p align="center">
  <b>A loud, local mail client for Windows.</b><br>
  Mail, calendar, contacts and tasks. No server in between, no telemetry, no cloud copy.
</p>

<p align="center">
  <a href="https://github.com/damienpeerbolte/re-wtf/releases/latest"><b>Download</b></a> ·
  <a href="#why-this-one">Why</a> ·
  <a href="#features">Features</a> ·
  <a href="#shortcuts">Shortcuts</a> ·
  <a href="#security">Security</a> ·
  <a href="#build-it-yourself">Build</a>
</p>

![A suspicious mail in RE:WTF, with the reasons why it can't be trusted](assets/screenshot.png)

## Why this one

- **It stays yours.** The app talks straight to your own mail provider. Mail, search index and settings live on your PC.
- **It tells you what smells.** A suspicious mail lists the reasons: a forged sender, a reply that goes elsewhere, a link that lies.
- **It doesn't make you wait.** Lists, search and actions use the local copy, also offline. Tested with 50,000 mails.
- **It runs from the keyboard.** `Ctrl+K` finds mails, people, folders and commands.
- **It treats providers alike.** Microsoft, Google and plain IMAP share one inbox and the same buttons.

![The command palette, searching commands, folders and mails at once](assets/screenshot-palette.png)

## Features

| | |
|---|---|
| **Accounts** | Microsoft 365, Outlook.com, Gmail, Google Workspace, IMAP and POP3. CalDAV and CardDAV for calendars, contacts and tasks. |
| **Reading** | One combined inbox, conversations, focused inbox, Gmail tabs, mentions, categories, snooze, pinning and search folders. |
| **Writing** | Rich text, signatures, templates, undo send, send later, recall for Microsoft 365, sensitivity, mail merge and voting buttons. |
| **Automation** | Rules, Gmail filters, quick steps, out of office replies and unsubscribing from newsletters. |
| **Calendar** | Day, week, month and list views, invitations, recurring events, reminders, holidays, free/busy and meeting rooms. |
| **The rest** | Contacts with photos, tasks, notes, shared mailboxes, PST import, S/MIME with a check for revoked certificates, and read aloud for mail and for the button or field you are on. |
| **Projects** | A board per project with mails, attachments, appointments, tasks and notes from every account. Drag the cards along. |
| **Receipts drawer** | Finds invoices, receipts, tickets and parcels in your mail, adds up the amounts and saves them for Excel. |
| **Mail Wrapped** | Your year in mail: who you mail most, your slowest reply and your worst Monday. |
| **WTF meter** | Scores how absurd a mail is, from its words alone, on your own computer. Turn it off in **Settings > Look**. |
| **Looks** | Four themes: Acid, Blackout, Toxic Pink and a light one. English and Dutch. |

And two things for bad days:

- **Inbox zero:** deals with your mail one at a time, using only the keyboard.
- **Panic:** `F12` blurs the whole window.

## Install

1. Download `RE-WTF-setup.exe` from [Releases](https://github.com/damienpeerbolte/re-wtf/releases/latest).
2. Run it. It installs for your own user only, without administrator rights.
3. Add an account.

The setup is not digitally signed, so Windows SmartScreen may warn about an unknown publisher. Reading and writing mail needs the Microsoft WebView2 Runtime.

To install without a window, use `/silent`. To pick another folder, add `/folder <path>`.

### Microsoft and Google accounts

- **Microsoft:** enter your address and choose **Sign in with your browser**. To use your own registration in Microsoft Entra instead, choose **Use my own registration** and follow the steps in the app.
- **Google:** use an app password for mail only. For calendar, contacts and tasks too, create a Google Cloud project with the Calendar, People and Tasks APIs and a desktop OAuth client, then enter its client ID and secret in RE:WTF.

## Shortcuts

| Keys | Action | Keys | Action |
|---|---|---|---|
| `Ctrl+K` | Find or do anything | `Ctrl+N` | New mail |
| `Ctrl+R` | Reply | `Ctrl+Shift+R` | Reply all |
| `Ctrl+F` | Forward | `Backspace` | Archive |
| `Delete` | Delete | `Ctrl+Z` | Undo |
| `F5` or `F9` | Refresh | `Ctrl+Shift+S` | Snooze |
| `Ctrl+Shift+Z` | Inbox zero | `F12` | Panic |
| `Ctrl+1` to `Ctrl+7` | Mail, calendar, people, tasks, notes, projects, receipts | `Ctrl+,` | Settings |

The full list is in Settings, where you can also turn on extra Gmail or Vim style keys.

## Security

- Passwords and tokens are encrypted with Windows DPAPI.
- Connections use TLS 1.2 or higher. An unknown certificate is refused unless you approve that exact one.
- Scripts in mail never run. Remote images and trackers stay blocked until you allow them.
- Programs sent as attachments can't be opened from the app.

The local copy of your mail is not encrypted separately. Use BitLocker to protect it if your PC gets stolen.

## What's missing

Support for screen readers such as Narrator and NVDA. Translation and OneDrive or Drive links are left out on purpose, because everything stays local.

## Build it yourself

You need Windows, the Visual Studio C++ build tools and Node.js.

```powershell
.\build.ps1          # build
.\build.ps1 -Run     # build and start
.\build.ps1 -Setup   # build RE-WTF-setup.exe
```

The first build downloads the WebView2 SDK from NuGet and checks its checksum.

| Folder | Contents |
|---|---|
| `host/` | The C++ side: mail engine, storage and Windows integration |
| `ui/` | The interface, in React and TypeScript |
| `setup/` | The setup program |
| `tests/` | Automated tests and the simulated servers |
| `include/`, `lib/`, `bin/`, `cmake/`, `share/` | The creact runtime |

## Credits

RE:WTF is made with [**Creact**](https://github.com/getcreact/Creact): a C++ runtime that turns React into a native Windows app, without a browser around it. The interface is written in TypeScript and runs on it; only the text of a mail and the setup program are drawn by something else. Thank you!

## License

RE:WTF is built on [creact](https://github.com/getcreact/Creact), which is licensed for **noncommercial use only**. See [LICENSE](LICENSE) and [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
