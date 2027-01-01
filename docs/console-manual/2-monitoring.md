# 2. Monitoring

[Manual](README.md) · before: [First start](1-first-start.md) · next: [Network functions](3-network-functions.md)

## Network overview

The first screen. Every function reports every ten seconds, and the screen follows by itself.

![Network overview](images/overview.jpg)

| Part | What it tells you |
|---|---|
| **Running** | Functions that report and whose databases answer |
| **Needs attention** | They run, but something is not right: a database does not answer, or changed settings wait for a restart |
| **Down** | Reported before, and no longer |
| **Not started** | Never reported. Normal for functions that you do not use |
| **Databases** | How many connections to databases answer |
| **Requests** | Requests answered in a second by all functions, and how many failed |
| **The system** | The main systems, and how they are connected. The edge of a block is green when all of it runs, amber when something needs attention, red when something is down. Click a block to open it |
| **Requests answered in a second** | The chart since you opened the page |
| **Busiest functions now** | Where the load is. Click one to open it |
| **Areas** | The same by area |
| **Needs a person** | The list to work through. Each line says what is wrong and leads to the function |

**A daily look takes a minute:** "Down" is 0, all databases answer, "Needs a person" is empty, and **Approvals** has nothing waiting.

## All network functions

![All network functions](images/functions.jpg)

One card for each function, with its full name and its specification. Search by short name, full name or specification, or show only those that are down or need attention. A click opens the page of the function.

Under **Status** of a function you see each instance: where it runs, since when, the version of its settings, its requests and its errors. Two
instances with different versions of the settings mean that one was not restarted yet.
