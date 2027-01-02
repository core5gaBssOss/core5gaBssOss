# 12. Network data

What the network has to know and you change often: which devices are stolen, how each kind of SMS is treated. Each table has its own
screen in the menu **Network data**. They all work in the same way, and a new table of a later version comes here by itself.

![Devices](images/network-data-devices.jpg)

| To | Do this |
|---|---|
| Find a row | Write any part of it into **Search**. 200 rows come at once, then **Show more** |
| Add or change one | **Add** or **Change**, fill in the fields, give a **Reason**, **Save**. Each field has its help below it |
| Delete one | **Change**, give a reason, **Delete** |
| Bring many | **Read from a file (CSV)**: the first line has the titles or the short names of the columns. All rows are taken, or none, and a wrong line is named |
| See who did what | **Who changed what**, at the bottom: when, who, why, and what was there before |

The function has a change after about two seconds, without a restart. There is no second person for it, so that a stolen phone is
blocked at once. You need the right `function_table:change` (role network configuration engineer); with `function_table:read` you can look.

When somebody else changed a row while you had it open, the console says so and changes nothing. Read it again.

## Example: block a stolen phone

1. **Network data, Devices, Add.**
2. *IMEI, or its first digits*: the first 14 digits of the IMEI, for example `35209900123456`. The last digit is a check digit: leave it out.
3. *May be used*: Prohibited. *Reason*: Stolen. *Note*: the number of the police report.
4. Give the reason of the change and save.

The phone is refused when it registers next. The AMF asks the register only when its setting *equipment check* is on.
8 digits are a whole model. A longer number is stronger than a shorter one, so one phone of a prohibited model can be permitted.

## Example: one-time codes before advertising

1. **Network data, SMS message types, Add.** *Name*: one-time codes. *Place*: 10. *Direction*: To a phone. *Number begins with*: the
   number of the bank's sender. *Is it allowed*: Allowed. *Priority*: Urgent.
2. Add a second one. *Name*: advertising. *Place*: 20. *Number begins with*: the number of that sender. *Priority*: Low.
   *Most each second*: 50.
3. In the settings of the SMSF set *Places for SMS to phones that only urgent message types get* to 1.

The type with the lowest place that fits decides. An SMS that fits none is allowed, with normal priority and no limit.

## Example: a taxi company may see where its drivers are

1. **Positions of the cells**: one row for each cell, best from a file: network code, NR cell identity, latitude, longitude, radius.
2. **Who may locate phones, Add.** *Identification*: the one that the company's application gives (`afId`). *Kind*: Service of a
   company. *May ask*: yes. *Not more exact than*: for example 1000 metres.
3. **Who may locate a subscriber, Add.** *Subscriber*: `imsi-...` of the driver. *Client*: the identification of the company.
   *May locate*: Yes. Do this only when the driver has agreed, and write into the note how.
4. **Location requests and positions** shows each request: who asked, for whom, the result and the position.

Who is not in these tables is refused. Emergency services need a row in *Who may locate phones*, and no consent of the subscriber.

Positions say something about a person. The last screen needs the right `personal_data:read`, which only the role *auditor* has
at the start. Its rows are deleted after the days in the GMLC's setting `request_log_days` (30).

The position is the area of the cell, not the exact place. A cell that is not in the table gives no position.
