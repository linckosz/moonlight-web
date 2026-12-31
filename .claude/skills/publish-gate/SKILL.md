---
name: publish-gate
description: The check made on anything about to leave the machine - commits to push, a pull request title and body, an issue or a comment, an attached log or screenshot. Looks for secrets, personal data, stray files and harness changes. Load it before a push, before opening a pull request, and before posting any text or file.
user-invocable: false
---

# Before anything leaves the machine

Everything pushed or posted is public and stays public: it is copied, indexed and cached even
if it is deleted later. This check runs on the **exact** content that will leave, after the
last edit, not on an earlier version.

## 1. What is in the commits

```bash
git fetch upstream 2>/dev/null || git fetch origin
git log --oneline <base>..HEAD
git diff --stat <base>...HEAD
git diff <base>...HEAD --submodule=short | grep '^[-+]Subproject'    # must print nothing
```

`<base>` is `upstream/main` on a fork, `origin/main` otherwise.

- Only files that belong to the subject. Nothing from `.env`, `build*/`, `node_modules/`,
  logs, coverage output, editor folders, `.claude/work/`, `.claude/handoffs/`.
- No submodule pointer change, unless that is the subject.
- No change to `AGENTS.md`, `CLAUDE.md`, `.claude/` or `.github/` in a feature or a fix.
- Every commit message, not only the last one: it is published too.

## 2. Secrets

Search the diff, the commit messages and the text to post for:

- tokens, keys, passwords, PINs, session cookies, sign-in links, private key blocks;
- the project's service variables with a value (`MW_PDNS_TOKEN`, `MW_RDV_OWNER_SECRET`, …);
- anything copied from a `.env`, a `server.json`, a log or a terminal.

A secret found in a commit is not fixed by a new commit that removes it: stop, tell the user,
and treat the secret as exposed if the commit was ever pushed.

## 3. Personal data

Search text **and binaries** (images, archives, compiled files, fixtures):

- home-directory paths (`C:\Users\<name>`, `/home/<name>`, `/Users/<name>`);
- machine names, account names, e-mail addresses, real names that are not already public as
  the author;
- IP addresses that are not documentation ranges, MAC addresses, Wi-Fi names, domain names
  of a private installation;
- device names and identifiers in logs;
- screenshots: window titles, taskbars, browser tabs, notification pop-ups, address bars;
- links that only the author can open (private documents, chat or session links);
- the commits themselves: the author name and e-mail address of each one become public.

```bash
git diff <base>...HEAD --name-only --diff-filter=AM          # then, for each binary file:
strings -a <file> | grep -iE 'users[\\/]|/home/|@[a-z0-9-]+\.'
git log --format='%an <%ae>' <base>..HEAD | sort -u           # what each commit publishes
```

Show the user the author line. If it is a personal address they did not mean to publish,
stop: they choose between keeping it and GitHub's `noreply` address, and they redo the
commits themselves.

Replace with invented values (`192.0.2.10`, `example.com`, `<user>`), never with a slightly
edited real one.

## 4. The text itself

- A pull request, an issue or a comment is written in English, in the first person, as the
  author. It claims only what was tested, and says how.
- It says that an AI tool helped, when one did. The pull request template has a line for it.
- No quoted log longer than needed, and none before step 3 was applied to it.
- Nothing about a security weakness in released code: that is reported privately, the way
  `SECURITY.md` says, never in a public issue, pull request or comment.

## 5. The user says yes

Show the user, in full: the list of commits, the title and the body or the comment, and the
names of attached files. Then ask. One yes covers that content only; if anything changes
afterwards, show it again.

Never push with `--force`, `--force-with-lease` or `--no-verify`: the harness settings deny
all three. A branch that needs a forced push after a rebase is pushed by the user, by hand.

## Result

Report each of the five steps as done, with what was found. When a step could not be done
(a binary that could not be read, a base branch that could not be fetched), the gate has not
passed.
