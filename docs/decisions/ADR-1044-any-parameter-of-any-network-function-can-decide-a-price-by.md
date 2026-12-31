## ADR-1044: Any parameter of any network function can decide a price, by a setting

**Date:** 2026-12-31. **Status:** Accepted: the second half of the user's rule of 2026-12-31 ("All parameters in network protocol should be a chargeable characteristic").

**Context.** ADR-1042 made every parameter usable that reaches the CHF. Most parameters never do: the reason of a location report at the AMF, the identity of the server that asked the UDM. ADR-1003 has the place for them, the facts, but each fact needed code in the function that tells it.

**Decision:** The SBI server of `sbi_core`, which every function uses, tells them. The setting `told_parameters` has a list of rules:

| Member | Meaning |
|---|---|
| `operation` | method and path as the function has it, e.g. `POST /nsmf-pdusession/v1/sm-contexts` |
| `parameter` | `request:` or `response:` and a JSON pointer, or `path:`, `query:`, `header:` and a name |
| `subject` | who it is true for: a parameter, such as `request:/supi`, or a name, such as `network`. An S-NSSAI gives the name of the slice |
| `fact` | its name in a price: `fact.<name>` |
| `forget_after_minutes` | optional; without it the value stays until it changes |
| `first` | optional; the CHF is told before the operation is carried out, for the price of what it starts. The operation waits for that at most 0.5 s |

- A value is told after the operation succeeded, or, with `first`, before it. One that is absent says nothing. The same value is not told twice.
- The rules are in the settings of 41 functions, empty as shipped. An operator changes them on the console with typed fields, with a second person's approval, and they take effect without a restart (ADR-1029). A rule for an operation that the function does not have is refused.
- The CHF is told through the queue of ADR-1004: the function does not wait for the CHF, and a CHF that is away is told later.

- A function gets its token for this under the identity that it registered at the NRF. The first version made one up; a real NRF refused it, which the stand-in NRF of the test had not noticed. The test's NRF now checks it, and a rule on a server without an identity is refused.

**Not done:**
- NGAP, NAS, PFCP and SIP: what these carry is usable only as far as an SBI operation repeats it. Next: the same rules for the messages of the AMF, SMF, UPF and P-CSCF.
- What a function asks others (its own client requests) is not looked at; the rule belongs to the function that is asked.
- The operation and the JSON pointer are typed. The console does not offer them from the YAML yet.
- Not in `ddnmf`, `icscf`, `imsgwf`, `mmsc`, `nswof`, `scp`, `sepp` and `hello-nf`, whose settings do not have the common part (ADR-1029).
- Lists and objects have no value of their own; a rule names one member. A text above 200 octets is not told.
- A rule can tell the CHF personal data, such as a place. It stays in the operator's network and has to be allowed for this purpose; the console does not check that.

**Rejected alternatives.** *Code for each parameter*: it is what there was. *The CHF asks the functions*: it would need to know each API, and a charging request would wait for all of them. *Rules in the SCP*: functions also talk directly, and roaming traffic is protected there.

**Verified:** `ToldParameters.*` (4 tests, real TLS servers) in `told_parameters_tests`. Not measured: the cost for an operation that has a rule; one without a rule only looks at the list.
