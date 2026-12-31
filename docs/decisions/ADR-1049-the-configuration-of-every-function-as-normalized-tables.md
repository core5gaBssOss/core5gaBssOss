## ADR-1049: The configuration of every function as normalized tables after the standard

**Date:** 2026-12-31. **Status:** Accepted: the user chose PostgreSQL for the settings on 2026-12-31 ("Ok go ahead if that's the best option"). How it is built is ADR-1053.

**Context.** User, 2026-12-31: "Each NF needs configuration data model and object model as per standard", "please make sure it normalized", "Please check the NRM of the standard", "I'm expecting more than 1000 plus tables covering core,chf , BSs , oss", "Also check SID on TMforum". Today the settings of a function are one JSON document in etcd (ADR-1022). A document can be checked against a schema, but it has no keys between functions and no history for one value.

**Decision:** `tools/nrm/config_model.py` derives the model from the published files, none of it by hand.

| Part | Source |
|---|---|
| Network functions | the 5GC and edge NRM of 3GPP: `TS28541_5GcNrm.yaml`, `TS28538_EdgeNrm.yaml`, `TS28623_*`; 33 of our functions have a class there |
| What we can set in addition | the JSON schemas of the console |
| BSS | the resources of the TM Forum Open API files in `specs/tmforum`, which follow the SID |

The same rules make tables of all of them:

- one value is a column; a group of at most four values is columns, a larger one a table;
- a list is a table with a row for each entry, a map a table by its key;
- a large type used in several places is one shared table with a foreign key;
- a setting of ours that is an attribute of the standard is kept once, under the standard's name.

The draft has 2,836 tables, of 2,216 distinct shapes. They load into PostgreSQL. About 200 tables exist today.

**Where the settings are kept.** PostgreSQL as the master with one schema for each function, and etcd only to bring a change to the running functions, since only a relational database can hold keys and checks between these tables. The cost is a move for every function; AMF, SMF, UPF and CHF would be first. Only settings: sessions stay in Valkey, balances in PostgreSQL, CDRs in Doris.

**Not done:**
- No function reads its settings from these tables.
- The radio NRM is left out: the radio is not ours.
- ADRF, CAPIF, CBCF, the IMS nodes, UAE, VAE, SMSC and TNGF have no class in the NRM; for them only our own settings are modelled.
- TMF727 is missing: its file cannot be fetched by a program. The SID itself (GB922) is for members only, so the model follows the Open APIs.
- `selectionConditions` is indented wrongly in `TS28541_5GcNrm.yaml` (line 579); the tool reads it as the text of the standard means it.

**Rejected alternatives.** *Keep the documents and only draw a model*: the drawing and the settings would drift apart. *A document database*: it would keep today's shape, without keys between functions. *Write the tables by hand*: thousands of names to invent or misspell.

**Verified:** the generated SQL loads into PostgreSQL without an error, 31 December 2026. No test runs in CI, since nothing uses the tables yet.
