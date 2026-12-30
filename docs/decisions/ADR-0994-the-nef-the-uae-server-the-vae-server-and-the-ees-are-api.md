## ADR-0994: The NEF, the UAE server, the VAE server and the EES are API provider domains of CAPIF

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The CCF decides, but the server that has the API must ask it, check each call and write it down. Until now an
application needed a certificate and a token of the core itself to reach the NEF.

**Decision:** A library, `libs/capif-aef`, makes a server an API provider domain (TS 23.222 6.3.4 to 6.3.6: exposing,
publishing and management function). The NEF, the UAE server, the VAE server and the EES use it.

- **Start:** it registers with a credential of the operator, gets a certificate for each function, publishes the server's
  APIs, and does it again when something is lost. Keys and identifiers stay in `capif.state_dir`.
- **A call:** the certificate of the CCF's own CA says who calls. The negotiated method decides: PKI (the certificate) or OAuth (the token as well).
  A token holds for its owner, its server, its APIs and, with CAPIF_Ext1, its resources and operations.
- **What the CCF is asked** is kept for 60 s and dropped at once when the CCF tells of a change.
- **An application has no way past it:** routes that are not published service APIs refuse such a certificate.
- **Limits:** calls per second (429), in all and in time ranges (403). The count holds over a restart.
- **Logs** go to the CCF in groups.
- **Charging:** an API invoker pays like any AF (ADR-0897). `application_functions` of the NEF names, by API invoker ID, the AFs it may act for.
- **Settings:** `capif` in the configuration, off as shipped; on in Compose; `capif.enabled` in the Helm charts. The operator screens have the forms.

**Verified.** @V@

**Limits.** One replica: the counts and the keys are of one process. The identifier of an API invoker is known only after
onboarding, so its entry in `application_functions` needs a restart of the NEF; without entries every caller can name any AF.
While the CCF is away, an API invoker that this server has not seen yet is refused; for the others
the last answer holds. An API whose name is the first part
of its path is published under that name; the YAMLs give no other list. Not tried: Compose, a Kubernetes cluster, the operator screens in a browser, a load test.

**Rejected alternatives.** *A gateway in front of the servers:* TS 23.222 allows it, but it is one more hop and does not know the
resources. *The CAPIF check in each server by itself:* four copies of code that decides about access.
