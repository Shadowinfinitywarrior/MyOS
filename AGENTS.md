# Rules for all work in this repo

## Status words (use only these)
- **DONE:** you ran it in this session AND the output shows it works.
- **BUILT:** it compiles, but you have not run the feature.
- **NOT RUN:** you could not run it. Say why.
- **FAILED:** it ran and did not work.

Reading code is never proof. A successful build is never DONE.

## Working method
- Write the pass test before changing code.
- Each agent works on one task at a time.
- Never print fake or placeholder results. If something is missing, print "not supported yet" and report it as not done.
- Never remove a working command or feature to fix a build.
- If a command is blocked or fails, stop that task and tell me. Never work around a block.
- No `git reset`, `checkout`, `restore` or `clean`. No commits. No wake-ups.
- Never erase `build/data.img`. Test on a copy.

## Subagents: use as many as useful
Start as many in parallel as the tool allows, one for each independent task. Don't create two for the same work.

### Read-only subagents (no approval needed)
Split searching, auditing and bug finding by area: boot, memory, scheduler, system calls, file systems, drivers, input, network, security, GUI, apps, Terminal, build and tests.

### Editing subagents
- Edit in parallel only when tasks touch different files.
- Each editing subagent gets its own git worktree and a written list of the files it owns. No file has two owners.
- If there is uncommitted work, stop and ask me to commit first, because worktrees only contain committed files.
- Only the main agent edits shared files: `Makefile`, `scripts/`, `include/`, `kernel/syscall.*`, `fs/vfs.*`, `AUDIT.md`, this file.
- Each subagent builds in its own worktree and leaves its changes uncommitted.
- The main agent applies the changes to the main tree one subagent at a time, including new files. After each one it runs `make` and the pass test. If it fails, stop and tell me.
- Do not delete a worktree until I say so.

### QEMU
- Run one QEMU at a time from the main tree.
- A subagent may run its own only with its own disk images, log file and ports.

### Checking subagents
- A subagent's report is a lead, not proof.
- The main agent must run the test itself on the combined code before writing DONE.
- Subagents follow every rule in this file.

## Reports
For each item give:
1. Status word
2. Exact command run
3. Real output lines that prove it (copied, not summarised)
4. Files changed

Without 2 and 3, the status cannot be DONE.

End each task with one table: item, status, command, output, files.

Then list what is NOT finished. If everything is finished, write "None".