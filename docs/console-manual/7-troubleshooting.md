# 7. When something does not work

[Manual](README.md) · before: [Customers and companies](6-customers.md)

## Signing in

| What you see | Why | What to do |
|---|---|---|
| The browser refuses the page | The certificate of the terminal is missing | Open the console with `scripts/lab/open-console.sh` |
| The code is refused | It is older than 30 seconds, or the clock is wrong | Wait for the next one. Check the clock of the computer |
| "account dormant" | No sign-in for 45 days | A security administrator has to open the account |
| Back at the sign-in page | 15 minutes without a click | Sign in again. Changes that were not sent are gone |
| A screen is missing | Your roles do not have it | See [roles](1-first-start.md#operators-and-roles) |

## Changes

| What you see | Why | What to do |
|---|---|---|
| The change was refused | A value does not fit | The message names the field. Correct it and send it again |
| No buttons at your own request | Nobody approves their own | Another person with the approver's role |
| Approved, but nothing changed | Settings take effect with a restart | Restart the function |
| The approval is gone | It expired after 72 hours | Send the change again |
| The function does not start after a change | A value is allowed but wrong, such as an address that nobody has | **Versions and history**, go back to the version before, restart |
| "No answer came back, but it may have been carried out" | The network of your computer changed in that moment | Look whether the change is under Approvals before you send it again |

## Functions

| What you see | What to do |
|---|---|
| **Down** | Look at the program: `docker ps`, `docker logs <name>`. The last lines say why |
| **Needs attention**, a database does not answer | Open **Databases** of the function: which one, which address. Is that server running? |
| Two instances with different versions of the settings | Restart the function |
| Everything is down at once | The function "Node configuration" or its database does not run. The network goes on, only the console does not see it |

## Customers

| The customer says | Look at |
|---|---|
| "No connection" | Is the order completed (**Look up an order**)? Suspended? Is the slice known everywhere ([step 2](4-set-up-a-network.md#step-2-slices))? Slice full (NSACF)? |
| "Connected, but no data" | Balance empty? A product that has a price for Data? Does a price with a rule exclude this use? |
| "It is slow" | Speed steps: how much was spent this month? The speed of the profile? |
| "I paid too much" | Is the currency of the balance the one of the product? It is not converted. Then **How a charge came about** with the reference of the charge |
| "My package is used up" | **What is left of the included amounts** |
| "My new product costs the old price" | Was it approved? Wait 30 seconds. Was it `modify` and not only a new product in the catalog? |

## Ask for help

Write down the function, the time, the message and the version (**Status**), and add the last lines of `docker logs`. Remove phone numbers, SIM identities and keys first.
