# 8. Databases and event bus

[Manual](README.md) · before: [When something does not work](7-troubleshooting.md) · next: [Complete examples](9-complete-examples.md)

Three kinds of stores hold the data of the network, and one bus carries events between functions.

![Where data is kept](images/diagram-data.jpg)

Menu **Monitoring > Databases and event bus**. Each store is there once, with all functions that use it. The same view is on the page of each function
under **Databases**.

The database `settings` has the settings of every function, in tables of its own for each. On the page of a function you see only its tables. A function
such as the UDM keeps no data of its own, and the page says where the data is. You change settings on the other pages of the function, not here.

![Databases and event bus](images/databases.jpg)

The console shows figures and the structure. It never shows a row of a table or a message, and it changes nothing in a database.

## PostgreSQL

### Performance

![Performance of a PostgreSQL database](images/postgres-performance.jpg)

The figures are asked every five seconds while the page is open. The charts start when you open it.

| Figure | Good | Look closer when |
|---|---|---|
| **Transactions** a second | Follows the traffic | It falls while the traffic stays |
| **Connections** | Under 80 % of the most | Above it, the mark turns amber. When all are used, functions are refused |
| **From memory** | 99 % and more | It stays under 95 %: the server needs more memory |
| **Wait for a lock** | 0, or 1 for a moment | The same number stays. See "Who waits for whom" below the charts |
| **Longest statement** | Under a second in normal service | Above 60 seconds |
| **Longest transaction** | Seconds | Above 15 minutes: old rows cannot be cleaned as long as it is open |
| **Statements that run at a time** | Well under the number of processors | It comes near to that number |
| **Log written** | Follows the traffic | It jumps without more traffic: something writes much more than before |

Under the charts: who waits for whom, what running statements wait for, and the busiest tables. In that table, **Read in full** with a high number under
**Rows each time** means a missing index. **Changed in place** is good when it is high: such a change needs no new entry in the indexes.

### Statements

![Statements that cost the most](images/postgres-statements.jpg)

The 50 statements that took the most time, with how often they ran, how long they took and how much they read. Order them by **Time in all** to find what loads the
server, and by **Average time** to find what makes somebody wait. Values, such as a phone number, are replaced by a question mark or `$1` before the text leaves the server.

The server must count its statements. A new lab does. On a server of your own:

1. Add `pg_stat_statements` to `shared_preload_libraries` in the settings of the server. Keep what is already in there.
2. Restart the server at a quiet time.
3. The extension itself is in the console's database already. If that server does not have it in its installation, install the "contrib" package first and run
   `deploy/db/operator_iam/23-database-view.sql` again.

### Improvements

![Improvements](images/postgres-improvements.jpg)

Fixed rules look at the figures and say what is wrong, why it matters and what to do. The number on the tab counts those marked **Now** and **Soon**.

| It looks for | Mark |
|---|---|
| 80 % of the connections in use, a transaction open for 15 minutes, a standby 10 seconds behind, an index that is not complete, automatic cleaning switched off | Now |
| A statement with 100 ms or more on average, run 20 times or more | Soon, or Now if it takes 30 % of all the time |
| A table that is often read in full, 20 % dead rows, two equal indexes, a rule between tables without an index, no second server, less than 95 % from memory, a full log | Soon |
| An index of 10 MB or more that was never used, a table that was never analysed, large temporary files, deadlocks, settings that wait for a restart | When there is time |

Where a command helps, it is there to copy. **Think before you use it:** the figures count from the last start of the count, so an index for the monthly bill looks unused
for 29 days. Changes of tables and indexes belong into the next version of the schema. Otherwise the next installation does not have them.

### Tables, sessions, server, settings

What is stored where, who is connected, and how the server is set: [chapter 3](3-network-functions.md#databases).

## Doris

Doris holds the charging records and the figures for the analytics.

![Performance of Doris](images/doris-performance.jpg)

The three charts show the last hour, from the server's own record of statements. It is up to a minute late.

| Figure | Good | Look closer when |
|---|---|---|
| **Answer time**, 95 of 100 are faster | Steady | It grows from day to day with the same traffic |
| **New records** a second | Follows the charging | 0 while customers are charged. The records then wait in the journal of the CHF |
| **Disk used** of each server | Under 75 % | 75 %, and at once at 85 %: near its limit Doris takes no more records |
| **Versions not merged** | Under 100 | 100 or more: loads are too small and too frequent. Near 2,000 Doris refuses loads |
| **Size of a piece** | 1 to 10 GB in a large network | Many pieces of a few kilobytes: too many buckets for the amount of data |

## Kafka, the event bus

The CHF can write each charging record to the bus (`cdr_event_bus_brokers`, empty as shipped, so off). The MFAF sends its notifications through it.

![Performance of the event bus](images/kafka-performance.jpg)

| Tab | What to look at |
|---|---|
| **Performance** | Messages written and read in a second, and how many wait for a reader. **Waiting** that grows all the time means that readers are slower than writers |
| **Topics** | Partitions, copies, how long messages are kept. **State** must say "Complete" |
| **Readers** | Each group, how many instances read, how far it is behind and in which topic. A group with waiting messages and 0 readers has stopped |
| **Brokers** | Which one controls the others, and how many partitions each leads |
| **Improvements** | One copy only, missing copies, no leader, a group that is behind, more readers than partitions |

**Held** counts the messages from the oldest to the newest. In a topic that keeps only the last message of each key it is less in truth.

## Valkey

Valkey holds the state of sessions in memory. The console shows its address and whether each function reaches it. It does not show its load.

## When a store is slow: where to start

1. **Overview:** does a function need attention because its database does not answer? Then look at that server first.
2. **Performance:** is the load higher than usual, or only the answer slower?
3. **Improvements:** work through **Now** from top to bottom.
4. **Statements**, by time in all. Is the first line new, or much more frequent than the week before? Then look at the function under its text.
5. PostgreSQL: **Who waits for whom**. The function in the last column holds the others up.
6. Write down the figures before you change something. Change one thing, and compare.
