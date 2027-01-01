# 3. Network functions

[Manual](README.md) · before: [Monitoring](2-monitoring.md) · next: [Set up a network](4-set-up-a-network.md)

Every function has the same page, with the same menu on its left.

![Page of a function](images/function.jpg)

Under the short name you see the full one and the specification, such as "CHF, Charging Function, TS 32.290, TS 32.291". All short names are in the [glossary](11-glossary.md).

The picture **What it works with** has each neighbour with the reference point on the line. A dashed block is outside of this system. A line without a number is an address in the
settings. Click a neighbour to go to it.

| Entry | What it is for |
|---|---|
| **Status** | The function among its neighbours, its instances, and what is wrong with them |
| **Settings** | All settings by topic: identity and addresses, connections, charging, security, databases, capacity, and the function's own topics |
| **Products and prices** | The products that depend on this function, and a new one that starts from it |
| **Interfaces** | Its reference points and who is at the other end |
| **Databases** | Where its data is, and what is in there |
| **Versions and history** | Who changed what and why, and the way back |
| **Restart** | Ask for a restart |

## Change a setting

![A change that is not sent yet](images/change.jpg)

1. Open the function and the topic. Below each field it says what the setting does. A star means that it must have a value.
2. Change the field. The box at the bottom lists every change, with the value before and after.
3. You can change more in other topics of the same function. All of it goes as one change.
4. Write the reason and choose **Submit change for approval**.
5. The second person approves it under **Control > Approvals**.
6. The function uses it after its next restart. Until then it "needs attention", so that you do not forget.

A value that does not fit is refused, with the field and the reason. Secrets are never shown: an empty field leaves the secret as it is.

What every setting does: [settings of every function](settings/README.md).

## Restart a function

**Restart**, a reason, **Ask for a restart**, and a second person approves it. The instances stop one after the other, so a function with two instances
keeps answering. With one instance there is a short gap: phones and other functions try again.

## Go back

**Versions and history** has each version with its author, its approver and the reason. **Go back to it** makes a new change with the old values. It also needs a
second person and a restart. Nothing is deleted from the history.

## Databases

![Databases of a function](images/database-tables.jpg)

The list has each database of the function, with its address, the login, and whether the function itself reaches it. **Change address** is a setting like any
other. The data does not move: the other server must have it already.

**Tables and load** opens what a database administrator looks at first. Its load, the costly statements and the improvements have
[a chapter of their own](8-databases-and-event-bus.md). The other tabs:

| Tab | What you see |
|---|---|
| **Tables** | Size, number of rows (an estimate of the server), size of the indexes, dead rows, last vacuum, and what the function may do with the table. **Open** shows its columns, keys, rules, indexes and partitions |
| **Server** | Version, start, size, connections, whether it is a copy of another server, how often data was found in memory |
| **Sessions** | Who is connected, from where, for how long, and who waits for whom |
| **Server settings** | The settings of the database server. Changed ones first, with what each does |

![Columns of a table](images/database-table.jpg)

It shows how data is kept, and never a row of it. It also changes nothing: a server setting is changed by whoever runs the database. Limits:

- **Valkey** has no tables. It holds the state of a function in memory. Only its address and its answer time are shown.
- **A PostgreSQL server of its own**, as lawful interception can have, is not shown: the console has no login there, on purpose.

## Reference points

![Reference points](images/reference-points.jpg)

All reference points of the 5G system: which functions are at both ends, whether it is in this release, and links to the settings at **both** ends. Use it
when you connect two functions: an address, a certificate or a timer often has to fit on both sides.
