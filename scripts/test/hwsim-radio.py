#!/usr/bin/env python3
"""Creates simulated Wi-Fi radios in the network namespace of the caller, which needs CAP_NET_ADMIN
there and the kernel module mac80211_hwsim on the host. They end with the namespace.
  hwsim-radio.py <how many>
Numbers: include/uapi/linux/genetlink.h and drivers/net/wireless/virtual/mac80211_hwsim.h of Linux."""
import socket, struct, sys

NLM_REQUEST_ACK, NLMSG_ERROR = 0x5, 2
GENL_ID_CTRL, CTRL_CMD_GETFAMILY, CTRL_ATTR_FAMILY_ID, CTRL_ATTR_FAMILY_NAME = 16, 3, 1, 2
HWSIM_CMD_NEW_RADIO = 4
NETLINK_GENERIC = 16


def call(sock, family, command, attributes=b""):
    body = struct.pack("BBH", command, 1, 0) + attributes
    sock.send(struct.pack("IHHII", 16 + len(body), family, NLM_REQUEST_ACK, 1, 0) + body)
    payload = b""
    while True:
        data = sock.recv(65536)
        while data:
            length, kind = struct.unpack("IH", data[:6])
            if kind == NLMSG_ERROR:
                error = struct.unpack("i", data[16:20])[0]
                if error < 0:
                    raise OSError(-error, "netlink")
                return payload
            payload, data = data[20:length], data[(length + 3) & ~3:]


sock = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, NETLINK_GENERIC)
sock.bind((0, 0))
name = b"MAC80211_HWSIM\0"
attribute = struct.pack("HH", 4 + len(name), CTRL_ATTR_FAMILY_NAME) + name + b"\0" * (-len(name) % 4)
try:
    answer = call(sock, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, attribute)
except OSError as error:
    sys.exit(f"no simulated Wi-Fi in this kernel ({error}): sudo modprobe mac80211_hwsim radios=0")
family = None
while answer:
    length, kind = struct.unpack("HH", answer[:4])
    if kind == CTRL_ATTR_FAMILY_ID:
        family = struct.unpack("H", answer[4:6])[0]
    answer = answer[(length + 3) & ~3:]
for _ in range(int(sys.argv[1])):
    call(sock, family, HWSIM_CMD_NEW_RADIO)
