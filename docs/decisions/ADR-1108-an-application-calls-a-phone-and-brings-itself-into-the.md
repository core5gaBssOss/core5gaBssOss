## ADR-1108: An application calls a phone and brings itself into the call through the MMTel enabler server

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step I of four that the user approved).

**Context.** With ADR-1105 a company can bring its application into a call, but it has to speak the language of the IMS for it: media with their channels, endpoints and types. And its application had to be put in the operator's repository by hand. TS 23.392 has a server between the two, the MMTel enabler server, with the services of TS 29.392.

**Decision.** `nfs/mmtel`, which is an application function of its own for the NEF (`3gpp-ims-sm`) and offers:

- **`MMTel_DCAppManagement`:** a provider gives its applications and their packages, changes, reads and deletes them. The DCSF gets the packages from here (`application_repository_url` is `https://<mmtel>:7871/mmtel-packages/v1`). The ID that an application gets is the one in the rights of a user in the HSS.
- **`MMTel_DCAppCall`:** one request calls a phone and gives it the list of its applications, or one of the company's. Another one brings an application into such a call.
- **`MMTel_CallControl`:** the same sessions as at the NEF, for a company that wants to say each media itself.
- **`MMTel_CallEvent`:** the news of a company's calls go to an address that the operator has set, as 5.4.2.2.2 says.
- **Price:** for each call that the phone took, and each application that came into one (rating group 38). Nothing for a call that nobody took, and nothing for taking something away.

**Through the NEF, not directly to the IMS AS.** The NEF already finds the IMS AS of a user, keeps the sessions of each company apart, and is the one place where the network is opened. A company has one contract, here; the NEF sees this server.

**Choices where the standard is open.**

- `callResult` and `result` say that the network has taken the request. Whether the phone took it comes as a notification, as in ADR-1105.
- `DcAppUpdateParameters` has no attributes in the YAML, because their indentation makes them part of its description. They are read as table 6.1.6.2.7-1 has them.
- `appPkg` is base64. The YAML says "binary", which JSON does not have.
- `mediaResourceInfo` is an object without a type. In a notification it is `ImsSessionEventNotification` of TS 29.175, which has the address where the company's end of a channel connects to.
- No message says where a company's channels end. It is a setting, `data_channel_end`.

**Rejected alternatives.**

- *Put the services into the NEF.* They are of another specification and another trust: here an application has packages that phones run.
- *Wait with the answer until the phone took the call.* A person may need longer than an HTTP request lives.

**Limits.**

- **No voice and no video.** The IMS AS starts calls that have data channels and nothing else, so "call two people and connect them" is not there. A request for voice alone gets `FAILED`.
- `update-dc-media` is for calls that this company started or changed here; the request does not name the users of any other call.
- Of a profile only `appVal` (the end) has an effect. The rest, such as `autoload`, `suppScnr` and `qosReq`, is kept and told, and the DCSF does not read it. `secCred` is not used.
- Every user who may have all applications may load those of every company; the rights in the HSS decide, not this server.
- News are sent once. A company that is away at that moment does not hear them.

**Verified.** 2027-01-02: `mmtel_tests` (7, with a scripted NEF) and `PcscfCall.AnApplicationCallsAPhoneThroughTheEnablerServer` with the real NRF, HSS, P-CSCF, I-CSCF, S-CSCF, IMS AS, DCSF, MF, NEF and enabler server, over mTLS with OAuth2: a phone of the test is called, loads the application from here through its bootstrap channel, the application comes into the call, a text goes from the company to the phone, and the company ends the call. Not tried with a real phone.
