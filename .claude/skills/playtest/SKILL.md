---
name: playtest
description: Rewrite the local, gitignored PLAYTEST.md in the toop repo root as a minimal, numbered playtest checklist of what changed since the last one, carrying forward checks that were never played. Use only when the user explicitly asks for it, e.g. /playtest, "write a playtest", "update the playtest checklist".
argument-hint: "[optional: what to focus the checklist on]"
---

# Rewrite PLAYTEST.md

`PLAYTEST.md` is the one list of what still needs a person to play it: feel, sound,
looks, and anything else the test suites can't judge. It is gitignored and lives in
the repo root (`git rev-parse --show-toplevel`; never type the path from memory).

## 1. Read the old checklist first

Overwriting it loses any check that was never played, so sort every item in it:

- **Reported fine, or ticked `[x]`:** drop it. Reports come in chat by number ("1.2
  broke", "all of 3 fine") and mean the numbers in the file as it is now, so match them
  up before renumbering.
- **Reported broken:** keep it if it has been fixed since, so the fix gets played. If it
  hasn't been fixed, leave it out and say so in your reply.
- **No result:** carry it forward. Reword it if the behaviour has changed, merge it if a
  new check covers it, and drop it only if what it checks no longer exists.

If the user says the old list is done or to start over, drop all of it.

## 2. Find what is new

- If args are given, the new checks cover exactly what they describe.
- Otherwise they cover every commit since the old file's `Covers` line
  (`git log <sha>..HEAD`), from any session, plus uncommitted changes. With no `Covers`
  line, start from the file's modified time. With no file, use the current branch's
  commits, or ask if that is `main`.
- Read only enough code to know what is visible in the game, which keys, flags and
  scenes trigger it, and what could break. Take the keys from `README.md`.

## 3. Write it

- **Fewest items, most coverage.** Merge checks made in the same place or by the same
  action. Leave out what the test suites already prove. Aim for 15 items or fewer,
  carried ones included; past that, merge harder before dropping anything.
- **One or two lines each:** what to do, then what should happen. Exact keys and scenes.
- **Numbered** `1.1`, `1.2` under `## 1. Category` headings, in the order they would
  be played.
- **Checklist only.** No history, results, explanations or next steps in the file.

```markdown
# Playtest: <short topic>

Covers `<short sha>`.

**Setup** (from the repo root)

    just run

## 1. <Category>
- [ ] **1.1** <do X> → <expect Y>
- [ ] **1.2** ...
```

`just run` builds the game and starts it on the repo's `assets/`. Add a flag such as
`--renderer=sdl` only when a check needs it. `Covers` is `git rev-parse --short HEAD`;
when args narrowed the list, keep the old file's `Covers` line instead, so the commits
left out are picked up next time.

## 4. Reply

Give the item count, how many were carried forward, and one line on what is covered.
List anything dropped without a result, and why. Don't repeat the checklist.
