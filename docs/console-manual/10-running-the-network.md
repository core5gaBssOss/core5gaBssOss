# 10. Running the network

[Manual](README.md) · before: [Complete examples](9-complete-examples.md) · next: [Glossary](11-glossary.md)

What to do each day, week, month and year, how to make a planned change, and what to do when something breaks.

## Calendar

| When | What | Where |
|---|---|---|
| **Each day**, 5 minutes | "Down" is 0. "Needs a person" is empty | Network overview |
| | Nothing waits that is older than a day. After 72 hours it is gone | Approvals |
| | No "Now" in the improvements of `charging` and `chf_cdr` | Databases and event bus |
| | New records arrive in Doris while there is traffic | Databases and event bus, Doris |
| **Each week** | A full backup at a quiet time, and a copy on another computer. **Service stops while it runs** | `make lab-backup`, [backup](../operations/lab-installation.md#backup-and-restore) |
| | Disk used by Doris, and how much it grew | Doris, Performance |
| | The ten statements with the most time. Is one new? | Databases, Statements |
| | Slices that come near to their most devices | NSACF, `slices` |
| **Each month** | After the first of the month: the spending of companies began at 0 | Company limits |
| | Restore one backup into a database next to the real one, and compare | [Restore](../operations/lab-installation.md#backup-and-restore) |
| | "Soon" and "When there is time" of all databases | Databases, Improvements |
| | Operators who left: take away their access | [Roles](1-first-start.md#operators-and-roles) |
| **Each quarter** | Stop one of two instances on purpose, and see the other take over | [Failover](../operations/failover.md) |
| **Before a year is over** | New certificates and keys. They are good for one year. Without new ones all functions stop talking to each other | [New certificates](../operations/lab-installation.md#new-certificates-and-keys) |

Backups do not start by themselves. `make lab-backup` stops what writes, saves everything and starts it again: choose the night. One PostgreSQL database
can be saved without a stop: [backup of the stores](../operations/schema-migrations-and-backup.md#backup-and-restore). Keep the key file of OpenBao apart from the backup. Without it the SIM keys are lost.

## A planned change

![From the form to the running function](images/diagram-change.jpg)

1. **Write down** what should be different afterwards, and how you will see it.
2. **Look at both ends.** Under **Interfaces** of the function you see who is on the other side. An address, a timer or a slice often has to fit there too.
3. **Change, give a reason, send.** In the reason, write why, and the number of your ticket. In a year, that is what you will look for.
4. **The second person** compares the value before and after, not only the reason.
5. **Restart at a quiet time.** The order for several functions: [step 7 of the set-up](4-set-up-a-network.md#step-7-restart-and-check). With one instance there is a short gap.
6. **Check** what you wrote down in point 1. Then the overview for ten minutes: no more failed requests than before.
7. **Not good?** **Versions and history**, **Go back to it**, approve, restart. Have the approver with you before you start, otherwise the way back has to wait for them.

## When something breaks

| Minute | What to do |
|---|---|
| 0 | Overview: what is down, and since when? One function, all with the same database, or everything? |
| 2 | Was something changed? **Versions and history** of that function. If yes, go back first and look for the reason later |
| 5 | The log of the function: `docker logs <name>`, the last lines |
| 5 | Its databases: do they answer? **Databases and event bus**, **Improvements**, "Now" |
| 10 | One of two instances is down: the other one serves. Restart the one that is down, and do not touch the other |
| 15 | Nothing helps: [ask for help](7-troubleshooting.md#ask-for-help) with the function, the time, the message and the version |
| After | Write down the cause. Is there a figure that showed it earlier? Put it into your calendar |

**What goes on by itself:** sessions of phones go on when the console or "Node configuration" is down. When Doris is down, the CHF keeps the records in its journal and writes them later. When the
CHF is down and has no second instance, no new grant is given, and a phone stops when its grant is used up.

## A new version

The top of every screen shows the version that is installed. The job `db-migrate` records it at each start of the lab; if the screen says "Version unknown", look at its log with `make lab-logs S=db-migrate`.

Follow [Upgrade](../operations/lab-installation.md#upgrade). In short: read the changelog, keep the old version in a second folder, `make lab-upgrade` (it makes the backup itself),
`make lab-registered`, `make lab-phone`. There is no service for about two minutes, and phones register again. The way back is `make lab-rollback`.

Changed settings are kept. New settings have the value they are shipped with: read [the reference](settings/README.md) for those in the changelog.

## How large

Look at these before the number of customers grows:

| What | Setting | As shipped |
|---|---|---|
| Devices and sessions in a slice | NSACF, `slices` | **100 devices and 200 sessions in slice 1-000001.** Raise it before you connect more |
| Addresses for phones | SMF, `ue_ipv4_pools`, and the same at the UPF | A /16: about 65,000 at one time |
| Connections to PostgreSQL | `max_connections` of the server | 300 |
| Disk for charging records | Doris | Look at "Size" and "Rows" of the table `cdr`, and work out the size of one million |
