## ADR-1051: The console offers what a price rule can name

**Date:** 2026-12-31. **Status:** Accepted: part of the user's rules of 2026-12-31 ("Platform should be highly configurable", "I want to see everything in gui and dashboard configured").

**Context.** With ADR-1044, ADR-1046 to ADR-1048 and ADR-1050 a price can ask for any parameter of any protocol. On the console the operation and the parameter had to be typed from memory.

**Decision:** The rule's fields offer, while the operator types, what the chosen function has:

| Field | What is offered |
|---|---|
| Operation | the operations that this function registers in its source, and its NGAP, NAS, PFCP or SIP messages |
| Parameter | the members of its request, answer or message, one level after the other, and its path and query parameters |
| Who it is true for | the same, `network`, and `ue` for a message |

- `gui/schema-gen/derive_told_parameters.py` reads the operations from the calls of `add_route()` and their contents from the 3GPP YAML with the same operation. So nothing is offered that the function does not have.
- Each protocol library lists what it can read (`parameters()`). A test writes `gui/schema-gen/message-parameters.json`, fails when it is stale, and checks that the program takes each parameter that is offered.
- The list has 1,345 operations and messages of 46 functions and is loaded only when the form needs it (about 0.1 MB compressed).
- Something else can be typed as before. The function decides when it takes the setting.

**Not done:**
- 15 operations have a path that is put together while the program runs; they are typed.
- Our own interfaces, such as callbacks and the `chf-admin` API, are in no YAML: their operations are offered, their contents are typed.
- The members of a map need a key, shown as `{key}`; the operator replaces it.
- Of a SIP header field only its value is offered; its other parameters are typed.
- For PFCP the console offers what TS 29.244 has in a message, but the SMF still takes a rule for an element in the wrong message (ADR-1048).

**Rejected alternatives.** *The running function tells its operations*: exact, but there is nothing to choose while it is down. *A picture of the whole tree*: some requests have thousands of values.

**Verified:** `MessageParameters.*` (`test_message_parameters.cpp`), and `gui/web/scripts/render_smoke.py`, which chooses an operation, a slice and its type in a browser, 31 December 2026. Not tried against a running console.
