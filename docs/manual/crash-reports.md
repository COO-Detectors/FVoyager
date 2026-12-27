# Crash reports

FVoyager can tell its developers when it crashes, through
[sentry.io](https://sentry.io), a service that collects such reports.
**Nothing is sent unless you say so.** Only the released packages can send
reports; a FVoyager you build yourself does not contain the feature.

## The viewer

The first time the viewer starts it asks whether to send reports. *Send
Reports* and *Don't Send* are remembered; *Ask Later* (or closing the
question) sends nothing and asks again next time. File ▸ Settings ▸ General ▸
*Send crash reports* changes the answer at any time, from that moment on.

With reports on, the viewer sends one when

- it crashes;
- a request from Python or another viewer fails in a way nobody foresaw, in
  the viewer or in the `fvoyager-server` it is connected to. Ordinary errors
  (no such file, a wrong ROI name) are not reported.

## fvoyager-server

Nobody is there to be asked, so the server sends nothing unless it is told
to, for one run:

```bash
fvoyager-server --send-reports true
```

or always, in `server.toml` ([where that is](opening-data.md#servers)):

```toml
[reports]
send = true
```

On a computer you share, that is for whoever runs the server to decide. The
portable server sends its reports with the computer's own `libcurl`, and says
so when it starts if there is none. A crash of the portable server is sent the
next time it starts.

## The Python client

Off unless you turn it on, and only with
`pip install "fvoyager[reporting]"`: see
[Error reports](../python/guide.md#error-reports) in the Python guide.

## What a report holds

| | In a report |
|---|---|
| Where the program failed: the functions it was in | yes |
| The versions of FVoyager, the operating system and the processor type | yes |
| The libraries it had loaded, with their paths. If FVoyager is installed in your home folder, that shows your user name | yes |
| The kind of error and its message, with anything that looks like a file name or is in quotes taken out | errors only |
| A random number made on this computer, to tell one computer crashing ten times from ten computers | yes |
| The contents of the program's memory: your images, headers, file names, passwords | no |
| Your scripts, settings, command line and environment variables | no |
| Your name, e-mail address or computer's name | no |

Like every server on the internet, sentry.io sees the address a report comes
from.

## Where reports wait

A report that cannot be sent, for want of a network, waits on your computer and
is sent later (at most ten wait). They are in these folders, those of the viewer
and of the server apart:

| System | Folder |
|---|---|
| Linux | `~/.local/state/fvoyager/crash-reports/` |
| Windows | `%LOCALAPPDATA%\FVoyager\crash-reports\` |
| macOS | `~/Library/Caches/FVoyager/crash-reports/` |

You can delete the folder whenever FVoyager is not running.
