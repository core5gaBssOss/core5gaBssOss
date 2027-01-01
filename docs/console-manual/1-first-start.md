# 1. First start

[Manual](README.md) · next: [Monitoring](2-monitoring.md)

## Install and start

On a Linux machine with Docker. What it needs and how long it takes: [installation of the lab](../operations/lab-installation.md).

```bash
git clone https://github.com/core5gaBssOss/core5gaBssOss.git && cd core5gaBssOss
make lab-build-fast LAB_BUILD_JOBS=8
make lab-up
make lab-registered        # must end with: 0 service(s) not registered
```

Optional, and a good test before you change anything: `make lab-phone` connects a simulated phone and checks that it is charged.

## Open the console

On the computer that runs the lab, as your own user, in a terminal on its desktop:

```bash
bash scripts/lab/open-console.sh
```

The script makes the two test logins, prepares a browser of its own and opens **https://127.0.0.1:8710**. Leave the terminal open: it shows
a new code every 30 seconds.

You need three things to sign in. Each alone is worth nothing:

| What | Where it comes from |
|---|---|
| The certificate of the terminal | The script puts it into the browser profile |
| A name and a password | The script shows them |
| A code that changes every 30 seconds | The script shows it. In a real network it comes from the operator's phone |

**Two logins, because changes need two people:**

| Login | What it does |
|---|---|
| `operator.lab` | Sees all screens, proposes changes, sells to customers |
| `approver.lab` | Approves or rejects what `operator.lab` proposed |

To play both on one computer, sign out and sign in with the other name. These are test logins. Never use them in a network with customers.

You are signed out after 15 minutes without a click, and after 8 hours in any case. A change that you did not send is then gone.

## Find your way

- **The menu** on the left has five parts: Monitoring, Network functions, Products and prices, Customers, Control. Type into "Search the menu"
  to jump to a function or a screen.
- **The dot** before a function shows its state: green runs, amber needs attention, red is down, grey was not started.
- **The address** in the browser belongs to the screen. Back and forward work, and you can send the link of one setting to a colleague.
- **Version:** at the top of every screen and on the sign-in page. Hold the pointer on it to see when it was installed. "Version unknown" means that the database does not answer or the version was never recorded: see [Running the network](10-running-the-network.md#a-new-version).
- **Colours:** top right. "Brand colours" is normal, "High contrast" is easier to read.
- You only see what your roles allow. A screen that is missing is a role that you do not have.

## Every change needs a second person

1. You change something, give a reason and send it.
2. It waits under **Control > Approvals**, for 72 hours at most.
3. Another person, with the approver's role, looks at it, writes a reason and approves or rejects it.
4. Nobody can approve their own request. The console and its database both refuse it.

![Approvals](images/approvals.jpg)

This holds for settings, restarts and products. Orders of customers, facts and purses take effect at once.

## Operators and roles

| Role | May |
|---|---|
| `shop_agent` | Onboard customers of their own shop |
| `shop_supervisor` | The same, and see personal data of these customers in clear |
| `back_office_agent` | Read orders, and see personal data in clear |
| `product_manager` | Propose products and prices |
| `catalog_approver` | Approve products and prices |
| `network_config_engineer` | Propose settings and restarts |
| `network_config_approver` | Approve settings and restarts |
| `li_config_engineer`, `li_config_approver` | The same two for the functions of lawful interception. The others do not see their settings |
| `security_admin`, `security_approver` | Propose and approve roles of operators |
| `auditor` | Read all records, change nothing |

Nobody can have the role that proposes and the role that approves the same thing.

**Not on the screens yet:** creating an operator and granting a role. A new operator needs a user at the identity provider (Keycloak in the lab) and
rows in the database `operator_iam`. [`deploy/keycloak/seed-lab-operators.sql`](../../deploy/keycloak/seed-lab-operators.sql) is a complete example.
An operator who has not signed in for 45 days is locked.
