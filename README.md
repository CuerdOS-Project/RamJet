# RamJet

RamJet is a small C daemon inspired by Rice/Ananicy. It scans `/proc` and applies
Ananicy-style `.rules` and `.types` definitions to process/thread priorities,
I/O priorities and OOM scores.

## What's new in 1.4 (Small, quick and lighter than before)

- **Bug fixes**:
  - `-f` was ignored: the config file was read before the options were parsed. CLI overrides are now stored and applied on top of the file.
  - SIGHUP now re-reads `ananicy.conf`, as the README and the log message say.
  - Signals are collected with `sigtimedwait()`, so one arriving during a scan is no longer delayed by a full `check_freq` interval.
  - Reject NaN and empty values for `-t`/`-T` (`-t nan` made the daemon exit 0).
- **Improvements**:
  - Invalid booleans in `ananicy.conf` now warn instead of being silently ignored, and are accepted case-insensitively.
  - The per-scan error total is logged at debug level only; each failure is already warned once.
  - stderr is line-buffered, so log lines stay whole when piped to journald or vlogger.


## Build

Dependencies are only the C toolchain and Linux headers:

```bash
make
make test
```

Install the binary **and** the default configuration:

```bash
sudo make install            # /usr/local/bin/ramjet + /etc/ananicy.d + /etc/ananicy.conf
sudo make install-bin        # binary only
```

`make install` never overwrites existing rules or types. When upgrading, copy
changed `.rules`/`.types` files by hand if you want the new definitions. To install under
another prefix (e.g. `/usr`), use `make install PREFIX=/usr` and adjust the
service files accordingly.

## Usage

```
❯ ramjet -h

ramjet 1.4.0 - process priority daemon (CuerdOS)

Usage: ramjet [OPTIONS]

Options:
  -c DIR      rules/types directory (default: /etc/ananicy.d)
  -f FILE     key=value config file (default: /etc/ananicy.conf)
  -t SECONDS  scan interval (default: 5, range 0.01..86400)
  -T SECONDS  cache TTL, 0 disables the cache (default: 60)
  -l LEVEL    log level: debug, info, warn, error (default: info)
  -n          dry run: log what would be applied, change nothing
  -d          shortcut for -l debug
  -V          print version and exit
  -h          show this help and exit

Signals:
  SIGINT/SIGTERM  stop
  SIGHUP          reload ananicy.conf, rules and types
```

Signals: `SIGINT`/`SIGTERM` stop the daemon, `SIGHUP` reloads `ananicy.conf`,
rules and types (command line options still take precedence) and flushes the
PID cache.

Tip: `ramjet -n -d -c /etc/ananicy.d` shows exactly which rules would be
applied to which processes, which is handy to validate new rules.

## Configuration

`/etc/ananicy.conf` (key = value):

| key | default | meaning |
| --- | --- | --- |
| `check_freq` | `5` | seconds between scans (0.01..86400) |
| `type_load` / `rule_load` | `true` | load `.types` / `.rules` files |
| `apply_nice` | `true` | apply nice values |
| `apply_ionice` | `true` | apply I/O priorities |
| `apply_oom_score_adj` | `true` | apply OOM score adjustments |
| `log_applied_rule` | `false` | log every applied rule (debug) |
| `loglevel` | `info` | trace, debug, info, warn, error, critical |

`apply_latnice`, `apply_sched` and `cgroup` keys are recognized but ignored
(RamJet does not manage scheduler policies nor cgroups).

Rules (`/etc/ananicy.d/**/*.rules`, one JSON object per line):

- `name` — executable name (`/proc/<pid>/exe` basename)
- `type` — inherits fields from a type definition
- `nice` (`-20` to `19`)
- `io-class` or `ioclass` (`realtime`, `best-effort`, `idle`)
- `ionice` (`0` to `7`; without a class it defaults to `best-effort`)
- `oom_score_adj` (`-1000` to `1000`, applied per process)

Files are loaded in sorted order; when a rule or type name is defined several
times, the last definition wins and a warning is logged. Invalid field values
are ignored with a warning instead of dropping the whole rule.

## How the cache works

Each scan, a matched process is skipped when its `pid` + `starttime` are
already cached, it still matches the same rule (`exec()` keeps both values), it
has not gained threads, and the cache has not expired.
Every `cache_ttl` seconds (default 60, `-T 0` disables) the cache is rebuilt:
dead PIDs are dropped and every priority is re-applied, so external changes
(e.g. a manual `renice`) are corrected within the TTL.

## Service files

Systemd:

```bash
sudo install -m 644 systemd/ramjet.service /etc/systemd/system/ramjet.service
sudo systemctl daemon-reload
sudo systemctl enable --now ramjet.service
```

The unit restricts capabilities to the ones ramjet needs. Do not remove
`CAP_SYS_PTRACE` (required to read `/proc/<pid>/exe` of other processes) or
`CAP_DAC_OVERRIDE` (required to write `oom_score_adj` of other users): without
them ramjet silently matches nothing or cannot adjust OOM scores.

For runit, place the `runit/` directory under the appropriate service directory.

## Priority inheritance

Children inherit nice, I/O priority and `oom_score_adj`. Rules for display,
login and session managers, `sshd` or `getty` should use the neutral
`Launcher` type; otherwise the whole session inherits their priorities.

## License

GPL-3.0, see [LICENSE](LICENSE).
