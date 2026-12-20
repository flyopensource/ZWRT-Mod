#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
End-to-end test of zte-roompond against a mock stock G1615 slave.

The mock speaks what the G1615 /bin/fttr (V3.0.6P2N3) sends, taken from the
binary (not from roompond): report_roompon_slave_cap 0x14ca0 (zlib, plain
names, only handled M->S ids), report BR0 0x1bad8, STA info 0x1bf80,
notify_roompon_slave_event_buf 0x1885c (MAC + BE event + body), and it
checks what the master sends against the AV5 master layouts.

The ZSCP part (event 17 requests, event 16 answers) follows the G1615
V3.0.6P3N4 /bin/fttr: zscp_slave_recv_cmd_req sub_29D60 (answer shells,
0x00 + zlib when the text is 16256 bytes or more), op handlers
0x2b7d4/0x2a528/0x33ee8/0x34888 (field names), sub_18BC8 (answer on a new
session to the master's 23003, no trailing sequence).

Usage (WSL or any Linux with qemu-aarch64):
  mock_slave.py <qroot> [<workdir>]
qroot holds the aarch64 sysroot pieces: lib/, usr/lib/, sbin/ubusd,
bin/ubus and zte-roompond. With RP_QEMU=0 the same layout holds native
binaries and they run without qemu. All MAC/SN/key values here are fake.
"""
import json, os, socket, struct, subprocess, sys, threading, time, urllib.request, zlib

QROOT = sys.argv[1]
WORK = sys.argv[2] if len(sys.argv) > 2 else "/tmp/rp-mock"
SOCK = os.path.join(WORK, "ubus.sock")
MASTER = ("127.0.0.1", 23003)
SLAVE_IP = "127.0.0.2"
SLAVE_MAC = "0011223344AA"          # fake
SLAVE_MAC17 = "00:11:22:33:44:aa"
# ZSCP slaves (fake): Z1 reports region code 0 (no mf_mqtt), Z2 region 410
# but never answers MF, so roompond must fall back to ZSCP.
Z1_IP, Z1_MAC, Z1_MAC17 = "127.0.0.4", "0011223344BB", "00:11:22:33:44:bb"
Z2_IP, Z2_MAC, Z2_MAC17 = "127.0.0.5", "0011223344CC", "00:11:22:33:44:cc"
FAKE_PSK = "mockpsk-secret1"

NAMES = {
    0: "ID_FTTR_CUSTOMIZE_START", 1: "ID_FTTR_REPORT_SLAVE_BR0_ADDRESS",
    2: "ID_FTTR_REPORT_SLAVE_STA_INFO", 3: "ID_FTTR_IPTVBIND_MASTER_TO_SLAVE",
    4: "ID_FTTR_WEBLOGINUSERPASS_MASTER_TO_SLAVE", 5: "ID_FTTR_WANLEDSTATUS_MASTER_TO_SLAVE",
    6: "ID_FTTR_SLAVE_BR0_UP_SLAVE_TO_MASTER", 7: "ID_FTTR_IPTV_BIND_SET_MASTER_TO_SLAVE",
    8: "ID_FTTR_SLAVE_OPTICAL_MASTER_TO_SLAVE", 9: "ID_FTTR_WLAN_RADIO_SET_MASTER_TO_SLAVE",
    10: "ID_FTTR_WLAN_RADIO_GET_MASTER_TO_SLAVE", 11: "ID_FTTR_WEB_MASTER_SYNCHRONIZE_SLAVE",
    12: "ID_FTTR_ZSCP_ALARM_SLAVE_TO_MASTER", 13: "ID_FTTR_SEND_ROOMPON_MASTEROUI_ANDSN",
    14: "ID_FTTR_SEND_LINKINFO_MASTER_TO_SLAVE", 15: "ID_FTTR_REPORT_STA_INFO_SLAVE_TO_MASTER",
    16: "ID_FTTR_ZSCP_OPERESP_S_TO_M", 17: "ID_FTTR_ZSCP_OPEREQ_M_TO_S",
    18: "ID_FTTR_WLAN_SET_MASTER_TO_SLAVE", 19: "ID_FTTR_PORT_VLAN_SET_M_TO_S",
    20: "ID_FTTR_PORT_VLAN_REPORT_S_TO_M", 21: "ID_FTTR_DHCP_FILTER_SET_MASTER_TO_SLAVE",
    22: "ID_FTTR_SLAVE_BOSA_MASTER_TO_SLAVE", 23: "ID_FTTR_PORT_ISOLATE_MASTER_TO_SLAVE",
    30: "ID_FTTR_MF_ALARM_S_TO_M", 31: "ID_FTTR_MF_CMDREQ_M_TO_S",
    32: "ID_FTTR_MF_CMDRESP_S_TO_M", 33: "ID_FTTR_MF_REPORT_S_TO_M",
    34: "ID_FTTR_REPORT_SLAVE_CAP", 35: "ID_FTTR_MF_PERF_DATA_SLAVE_AND_MASTER",
    36: "ID_FTTR_SLAVE_TSERVER_MASTER_TO_SLAVE",
}
# G1615 slave binary handler table 0x69ee4 (the ids it lists for <= 37).
SLAVE_HANDLED = [11, 4, 5, 8, 22, 10, 9, 13, 7, 14, 18, 21, 31, 17, 35, 36]
SLAVE_BINARY = list(range(1, 24)) + list(range(30, 36))

fails = 0
procs = []


def check(cond, what):
    global fails
    if cond:
        print("ok   ", what)
    else:
        fails += 1
        print("FAIL ", what)


def frame(t, payload):
    return struct.pack(">I", len(payload) + 1) + bytes([t]) + payload


def recv_exact(s, n):
    b = b""
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c:
            raise EOFError
        b += c
    return b


def recv_frame(s):
    ln = struct.unpack(">I", recv_exact(s, 4))[0]
    body = recv_exact(s, ln)
    return body[0], body[1:]


def connect_master(ip=SLAVE_IP):
    s = socket.socket()
    s.bind((ip, 0))
    s.settimeout(5)
    s.connect(MASTER)
    return s


def post_json(obj, compress=False, stock_pad=False, ip=SLAVE_IP):
    """One session as the G1615 does it: connect, post, read answer, close."""
    s = connect_master(ip)
    js = json.dumps(obj).encode()
    if compress == "stock" or (compress and stock_pad):
        # Stock PA_JSON_Sender_to_PlugC(compress=1): type 1 + 0x00 + zlib + NUL pad to len(js)+5
        z = zlib.compress(js + b"\0", 9)
        pkt = frame(1, b"\0" + z)
        if len(pkt) < len(js) + 5:
            pkt += b"\0" * (len(js) + 5 - len(pkt))
        s.sendall(pkt)
    elif compress:
        s.sendall(frame(0, zlib.compress(js + b"\0", 9)))
    else:
        s.sendall(frame(1, js))
    t, p = recv_frame(s)
    s.close()
    return t, json.loads(p.decode())


def send_event(ev, body, ip=SLAVE_IP, mac=SLAVE_MAC):
    s = connect_master(ip)
    s.sendall(frame(2, bytes.fromhex(mac) + struct.pack(">I", ev) + body))
    s.close()


def cjson_print(obj):
    """cJSON_Print layout (tabs, newlines), as the G1615 sends ZSCP answers."""
    return json.dumps(obj, indent="\t", separators=(",", ":\t")).encode()


def zscp_body(obj):
    """sub_29D60: 0x00 + compress2(9) of the text when it is >= 16256 bytes."""
    txt = cjson_print(obj)
    if len(txt) >= 16256:
        return b"\0" + zlib.compress(txt, 9)
    return txt


class ZscpSlave:
    """Answers event 17 like the G1615 fttr op table off_6AE58 (fake data)."""

    def __init__(self, ip, mac):
        self.ip, self.mac = ip, mac
        self.fail_next = False
        self.n_sta = 3

    def answer(self, req):
        P = req.get("parameter") if isinstance(req.get("parameter"), dict) else {}
        cmd, seq, rid = P.get("CmdType"), P.get("SequenceId", ""), req.get("id")
        res = {"Status": "0", "CmdType": cmd}
        # WLAN ops need a top-level string id, else the generic failure shape
        needs_id = cmd in ("GET_FSU_WLAN_SSID_INFO", "GET_FSU_WLAN_RADIO_INFO",
                           "SET_FSU_WLAN_SSID_INFO")
        bad = self.fail_next or (needs_id and not isinstance(rid, str)) or \
            not all(isinstance(v, str) for v in P.values())
        self.fail_next = False
        if bad or cmd not in ("GET_FSU_INFO", "GET_EX_STA_INFO", "GET_FSU_WLAN_SSID_INFO",
                              "GET_FSU_WLAN_RADIO_INFO", "SET_FSU_WLAN_SSID_INFO"):
            res = {"Status": "-1", "CmdType": cmd}
        elif cmd == "GET_FSU_INFO":
            res["FSUList"] = {"Num": "1" if P.get("MAC") == self.mac else "0",
                              "DeviceType": "G1615", "Manufacturer": "ZTE",
                              "SerialNumber": "ZTEGFAKE0002", "MAC": self.mac,
                              "SoftwareVersion": "V3.0.6P3N4", "DeviceStatus": "ONLINE",
                              "UpTime": "1234", "UplinkType": "Fiber",
                              "CpuPercent": "9", "MemPercent": "41"}
        elif cmd == "GET_EX_STA_INFO":
            res["SingleSta"] = "true" if P.get("MAC") else "false"
            res["List"] = [{"MAC": "A1A2A3A4%04X" % i, "UpLinkMaxNegotiationRate": "866",
                            "DownLinkMaxNegotiationRate": "866", "UpLinkNegotiationRate": "433",
                            "DownLinkNegotiationRate": "650", "AntennaNum": "2",
                            "CurrentChannelWidth": "80", "PowerLevel": "-55",
                            "WifiStandard": "ac"} for i in range(self.n_sta)]
        elif cmd == "GET_FSU_WLAN_SSID_INFO":
            res["FSUList"] = {"MAC": self.mac, "List": [
                {"SSIDIndex": str(i), "SSID": "mock-%d" % i, "ENCRYPT": "3",
                 "Enable": "1" if i in (1, 5) else "0",
                 "RadioType": "2.4G" if i <= 4 else "5G", "PWD": FAKE_PSK}
                for i in range(1, 9)],
                "HardwareSwitch2.4G": "true", "HardwareSwitch5G": "true"}
        elif cmd == "GET_FSU_WLAN_RADIO_INFO":
            if P.get("RadioType") not in ("ALL", "2.4G", "5G"):
                res = {"Status": "-1", "CmdType": cmd}
            else:
                res["FSUList"] = {"MAC": self.mac, "radioinfo": [
                    {"RadioType": "2.4G", "Enable": "1", "Channel": "6"},
                    {"RadioType": "5G", "Enable": "1", "Channel": "36"}]}
        res["SequenceId"] = seq
        out = {"errCode": "0", "result": res}
        if rid is not None:
            out["id"] = rid
        return zscp_body(out)


class SlaveServer(threading.Thread):
    """Listens on <slave>:23002 like G1615 lmCreateSocketListen."""

    def __init__(self, ip=SLAVE_IP, zscp=None):
        super().__init__(daemon=True)
        self.events = []
        self.zscp = zscp
        self.lock = threading.Condition()
        self.ls = socket.socket()
        self.ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ls.bind((ip, 23002))
        self.ls.listen(8)

    def run(self):
        while True:
            c, _ = self.ls.accept()
            c.settimeout(5)
            try:
                t, p = recv_frame(c)
            except Exception:
                c.close()
                continue
            c.close()
            ev = struct.unpack(">I", p[:4])[0]
            seq = struct.unpack(">H", p[-2:])[0]
            with self.lock:
                self.events.append((t, ev, p[4:-2], seq))
                self.lock.notify_all()
            if ev == 17 and self.zscp:
                # Nothing back on 23002 (sub_1CCA0); answer on a new session.
                try:
                    body = self.zscp.answer(json.loads(p[4:-2].decode()))
                    send_event(16, body, self.zscp.ip, self.zscp.mac)
                except Exception as e:
                    print("mock zscp answer failed:", e)

    def wait(self, n, tmo=8):
        end = time.time() + tmo
        with self.lock:
            while len(self.events) < n and time.time() < end:
                self.lock.wait(0.2)
            return list(self.events)


def q(*args):
    if os.environ.get("RP_QEMU", "1") == "0":
        return list(args)
    return ["qemu-aarch64", "-L", QROOT] + list(args)


def ubus(method, args=None, tmo=15):
    cmd = q(os.path.join(QROOT, "bin/ubus"), "-s", SOCK, "-t", str(tmo), "call",
            "zte.roompon", method)
    if args is not None:
        cmd.append(json.dumps(args))
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=tmo + 10)
    out = r.stdout.strip()
    return r.returncode, (json.loads(out) if out else None), r.stderr.strip()


def ubus_async(method, args, result):
    result["r"] = ubus(method, args)


def main():
    os.makedirs(WORK, exist_ok=True)
    conf = os.path.join(WORK, "zte_roompon")
    with open(conf, "w") as f:
        f.write("""config roompon 'global'
	option listen_device 'lo'
	option debug '2'
	option poll_interval '0'
	option mesh_enable '1'
	option oui 'AABBCC'
	option sn 'ZWRTTEST0001'
	option mf_timeout '5'
	option out_read_ms '300'
	option upgrade_port '23080'
""")
    if os.path.exists(SOCK):
        os.unlink(SOCK)
    # Not root: ubusd refuses to let the daemon publish its object unless
    # a root-owned ACL allows it; run as root or use a test ubusd build.
    procs.append(subprocess.Popen(q(os.path.join(QROOT, "sbin/ubusd"), "-s", SOCK)))
    time.sleep(1)
    state = os.path.join(WORK, "state.json")
    if os.path.exists(state):
        os.unlink(state)
    log = open(os.path.join(WORK, "roompond.log"), "w")

    def start_daemon():
        procs.append(subprocess.Popen(q(os.path.join(QROOT, "zte-roompond"), "-f", "-c", conf,
                                        "-s", SOCK, "-S", state), stderr=log, stdout=log))
        time.sleep(1.5)
    start_daemon()

    srv = SlaveServer()
    srv.start()

    rc, st, _ = ubus("status")
    check(rc == 0 and st and st["listening"] and st["port"] == 23003, "ubus status, listening")

    # 1. REPORT_CAP, stock compressed JSON (type 1 + 0x00 + zlib + trailing NUL pad)
    #    with colon-lowercase MAC as live CMCC G1615 V3.0.6P2T2 sends it.
    cap = {"rpcMethod": "Post", "parameter": {
        "CmdType": "ROOMPON_SLAVE_REPORT_CAP", "MAC": SLAVE_MAC17,
        "SlaveApiCapInStr": [NAMES[i] for i in sorted(SLAVE_HANDLED)] + ["ID_ZSCP_GET_FSU_INFO"],
        "BinaryCmptlist": [NAMES[i] for i in SLAVE_BINARY]}}
    t, r = post_json(cap, compress="stock")
    # Also verify legacy type 0 + zlib framing stays accepted.
    t0, r0 = post_json(cap, compress=True)
    check(t0 == 1 and r0.get("rpcMethod") == "Response", "legacy type 0 zlib CAP accepted")
    p = r.get("parameter", {})
    mc = p.get("MasterCapInStr", [])
    check(t == 1 and r.get("rpcMethod") == "Response" and p.get("Status") == "0",
          "CAP answer: type 1, rpcMethod Response, Status 0 (AV5 0x142bc)")
    check("31/ID_FTTR_MF_CMDREQ_M_TO_S" in mc and "32/ID_FTTR_MF_CMDRESP_S_TO_M" in mc
          and "5/ID_FTTR_WANLEDSTATUS_MASTER_TO_SLAVE" in mc,
          "MasterCapInStr has '%d/%s' entries for 5, 31, 32")
    check(all("/" in x for x in mc) and len(mc) == 32, "MasterCapInStr: 32 entries 0-23, 30-37")
    check(p.get("BinaryCmptlist") == [NAMES[i] for i in SLAVE_BINARY],
          "BinaryCmptlist = G1615 own list (names)")

    # 2. BR0 address (JSON type 1)
    br0 = {"rpcMethod": "Post", "parameter": {
        "CmdType": "ROOMPON_SLAVE_REPORT_BR0_ADDRESS", "SN": "ZTEGFAKE0001",
        "BR0_Address": SLAVE_IP, "MAC": SLAVE_MAC, "DhcpName": "G1615",
        "DeviceType": "G1615", "Manufacturer": "ZTE", "ManufacturerOUI": "FAKEOU",
        "HardwareVersion": "V1.0", "SoftwareVersion": "V3.0.6P2N3", "UpLinkType": "PON",
        "SupportedUniPorts": "GE:1;FE:0", "SlaveApiCap": "37 26 50 73",
        "VrDat": "should-not-be-stored", "zscpApiCap": "", "LanPort": "1"}}
    t, r = post_json(br0)
    check(t == 1 and r == {"parameter": {"CmdType": "ROOMPON_SLAVE_REPORT_BR0_ADDRESS",
                                         "Status": "0"}},
          "BR0 answer exactly as AV5 0x21dc0 (parameter, no rpcMethod)")

    # 3. registration pushes on 23002: 11, 5, 13, 14
    evs = srv.wait(4)
    ids = [e[1] for e in evs[:4]]
    check(ids == [11, 5, 13, 14], "registration pushes 11,5,13,14 in order: %s" % ids)
    if len(evs) >= 4:
        by = {e[1]: e for e in evs[:4]}
        m = by[11][2]
        check(all(e[0] == 2 for e in evs[:4]), "pushes are type 2 frames")
        check(len(m) == 672 and m[2] == 1 and m[28:42] == b"OBJ_MESHCFG_ID" and m[124] == 1,
              "event 11: 672 B, flag@2, OBJ_MESHCFG_ID@28, enable@124=1 (AV5 0x22b94, G1615 0x205e4)")
        check(by[5][2] == b"\0\0\0\0", "event 5: u32 WAN LED, 0 without netifd")
        o = by[13][2]
        check(len(o) == 74 and o[:9].rstrip(b"\0") == b"AABBCC" and
              o[9:].rstrip(b"\0") == b"ZWRTTEST0001", "event 13: OUI[9]+SN[65] (AV5 0x21cec)")
        check(by[14][2] == b"1;" + b"\0" * 30, "event 14: '1;' in 32 B (AV5 0x1c658)")
        seqs = [e[3] for e in evs[:4]]
        check(seqs == sorted(seqs) and seqs[0] >= 1, "u16 BE sequence increases: %s" % seqs)

    # 4. STA info
    sta = {"rpcMethod": "Post", "parameter": {
        "CmdType": "ROOMPON_SLAVE_REPORT_STA_INFO", "MAC": "a1a2a3a4a5a6",
        "Ifoffline": "false", "ParentMac": SLAVE_MAC.lower(), "Isslavesubdev": "true",
        "Interface": "wlan0", "PowerLevel": "-55", "upLinkNegotiationRate": "866",
        "downLinkNegotiationRate": "866"}}
    t, r = post_json(sta)
    check(r == {"Status": "0"}, "STA answer {'Status':'0'} (AV5 0x1a1c0)")

    rc, lst, _ = ubus("list")
    sl = (lst or {}).get("slaves", [])
    check(rc == 0 and len(sl) == 1 and sl[0]["mac"] == SLAVE_MAC17 and sl[0]["registered"]
          and sl[0]["clients"] == 1 and sl[0].get("SN") == "ZTEGFAKE0001", "ubus list shows the slave")
    sta2 = json.loads(json.dumps(sta))
    sta2["parameter"]["MAC"] = "b1b2b3b4b5b6"
    sta2["parameter"]["ParentMac"] = ""
    post_json(sta2)
    rc, lst, _ = ubus("list")
    sl = (lst or {}).get("slaves", [])
    check(rc == 0 and sl and sl[0]["clients"] == 2, "STA without ParentMac matched by peer address")
    rc, info, _ = ubus("info", {"mac": SLAVE_MAC17})
    check(rc == 0 and "VrDat" not in json.dumps(info), "VrDat not kept in info")

    # 5. MF GET_SFU_INFO: master sends event 31, slave answers event 32 on 23003
    n0 = len(srv.events)
    res = {}
    th = threading.Thread(target=ubus_async, args=("sfu_info", {"mac": SLAVE_MAC17}, res))
    th.start()
    evs = srv.wait(n0 + 1)
    mf = evs[n0] if len(evs) > n0 else None
    check(mf is not None and mf[1] == 31, "MF request is event 31")
    if mf:
        req = json.loads(mf[2].decode())
        P = req.get("Parameter", {})
        check(P.get("CmdType") == "GET_SFU_INFO" and P.get("MAC") == SLAVE_MAC and
              P.get("SequenceId", "").isdigit() and not mf[2].endswith(b"\0"),
              "event 31 body: {'Parameter':{CmdType,SequenceId,MAC}} without NUL")
        resp = {"result": {"errCode": "0", "Status": "0", "CmdType": "GET_SFU_INFO",
                           "DeviceType": "G1615", "SoftwareVersion": "V3.0.6P2N3",
                           "CpuPercent": "7", "MemPercent": "40",
                           "SequenceId": P.get("SequenceId")}}
        send_event(32, json.dumps(resp).encode())
    th.join(20)
    rc, out, _ = res.get("r", (1, None, ""))
    check(rc == 0 and out and out.get("ok") and
          out["response"]["result"]["CpuPercent"] == "7", "ubus sfu_info returns event 32 answer")

    # 6. MF timeout
    rc, out, _ = ubus("clients", {"mac": SLAVE_MAC17})
    check(rc == 0 and out and not out["ok"] and out["error"] == "timeout", "MF timeout reported")

    # 7. alarm (event 30)
    send_event(30, json.dumps({"sn": "ZTEGFAKE0001", "alarmid": "1"}).encode())
    time.sleep(0.5)
    rc, info, _ = ubus("info", {"mac": SLAVE_MAC17})
    check(rc == 0 and len(info.get("alarms", [])) == 1, "alarm stored")

    # 8. guards: reset and set_wifi refused by default, mf allowlist
    rc, _, _ = ubus("reset", {"mac": SLAVE_MAC17, "confirm": "factory-reset"})
    check(rc != 0, "reset refused (allow_reset 0)")
    rc, _, _ = ubus("set_wifi", {"mac": SLAVE_MAC17, "params": {"SSIDIndex": "1"}})
    check(rc != 0, "set_wifi refused (allow_wifi_set 0)")
    rc, _, _ = ubus("mf", {"mac": SLAVE_MAC17, "cmd": "SET_SFU_RECOVERY"})
    check(rc != 0, "mf refuses SET_SFU_RECOVERY")

    # 9. upgrade: image guard, URL, HTTP download from the slave address only
    bad = os.path.join(WORK, "bad.bin")
    with open(bad, "wb") as f:
        f.write(b"\0" * 1024)
    rc, _, _ = ubus("upgrade", {"mac": SLAVE_MAC17, "path": bad})
    check(rc != 0, "upgrade refuses a non-stock image")
    other = os.path.join(WORK, "other.bin")
    ohdr = bytearray(0x240)
    ohdr[0:12] = bytes.fromhex("999999994444444455555555")
    ohdr[0x180:0x180 + 26] = b"ZXHN G7615 V5 V3.0.6P3N3 "
    with open(other, "wb") as f:
        f.write(bytes(ohdr) + b"\0" * 64)
    rc, _, _ = ubus("upgrade", {"mac": SLAVE_MAC17, "path": other})
    check(rc != 0, "upgrade refuses an image of another model than the slave's DeviceType")
    img = os.path.join(WORK, "fw.bin")
    hdr = bytearray(0x240)
    hdr[0:12] = bytes.fromhex("999999994444444455555555")
    hdr[0x180:0x180 + 25] = b"ZXHN G1615 UNI V3.0.6P4N2"
    payload = bytes(hdr) + os.urandom(200000)
    with open(img, "wb") as f:
        f.write(payload)
    n0 = len(srv.events)
    res = {}
    th = threading.Thread(target=ubus_async, args=("upgrade", {"mac": SLAVE_MAC17, "path": img}, res))
    th.start()
    evs = srv.wait(n0 + 1)
    up = evs[n0] if len(evs) > n0 else None
    url = None
    if up:
        P = json.loads(up[2].decode())["Parameter"]
        url = P.get("UpgURL")
        check(P.get("CmdType") == "SET_SFU_UPGRADE" and P.get("AutoReboot") == "1" and
              url and url.startswith("http://127.0.0.1:23080/fw/"), "SET_SFU_UPGRADE with UpgURL %s" % url)
        # a request from another address is refused
        try:
            src = socket.create_connection(("127.0.0.1", 23080), timeout=5,
                                           source_address=("127.0.0.3", 0))
            src.sendall(("GET %s HTTP/1.0\r\n\r\n" % url.split(":23080")[1]).encode())
            got = src.recv(64)
            src.close()
            check(b"404" in got, "image refused to another host")
        except Exception as e:
            check(False, "other-host request: %s" % e)
        s = socket.create_connection(("127.0.0.1", 23080), timeout=5, source_address=(SLAVE_IP, 0))
        s.sendall(("GET %s HTTP/1.0\r\nHost: x\r\n\r\n" % url.split(":23080")[1]).encode())
        data = b""
        while True:
            c = s.recv(65536)
            if not c:
                break
            data += c
        s.close()
        body = data.split(b"\r\n\r\n", 1)[1] if b"\r\n\r\n" in data else b""
        check(body == payload, "slave downloads the exact image (%d bytes)" % len(body))
        send_event(32, json.dumps({"Result": "0", "return_Parameter": {
            "Status": "0", "CmdType": "SET_SFU_UPGRADE",
            "SequenceId": P.get("SequenceId")}}).encode())
    th.join(20)
    rc, out, _ = res.get("r", (1, None, ""))
    check(rc == 0 and out and out.get("ok"), "upgrade accepted by the slave (event 32)")
    send_event(33, json.dumps({"Result": "0", "return_Parameter": {
        "Status": "0", "CmdType": "SET_SFU_UPGRADE", "SequenceId": "1"}}).encode())
    time.sleep(0.5)
    rc, info, _ = ubus("info", {"mac": SLAVE_MAC17})
    check(rc == 0 and info.get("upgrade", {}).get("Result") == "0", "event 33 upgrade result stored")

    # 10. robustness: bad length, bad zlib, unknown slave event, oversized
    for bad_bytes, what in ((b"\x7f\xff\xff\xff\x01", "huge length"),
                            (frame(0, b"notzlib"), "bad zlib"),
                            (frame(2, b"\x01\x02"), "short binary"),
                            (frame(1, b"{not json"), "bad json")):
        try:
            s = connect_master()
            s.sendall(bad_bytes)
            s.settimeout(2)
            try:
                s.recv(16)
            except socket.timeout:
                pass
            s.close()
        except Exception:
            pass
    s = connect_master()
    s.sendall(frame(2, bytes.fromhex("DEADBEEF0001") + struct.pack(">I", 30) + b"{}"))
    s.close()
    time.sleep(0.5)
    rc, st, _ = ubus("status")
    check(rc == 0 and st["frames_bad"] >= 3 and st["slaves"] == 1,
          "daemon alive after bad input, bad=%s" % (st or {}).get("frames_bad"))

    # 11. daemon restart keeps the registration (state file)
    d = procs.pop()
    d.terminate()
    d.wait(5)
    start_daemon()
    rc, lst, _ = ubus("list")
    sl = (lst or {}).get("slaves", [])
    check(rc == 0 and len(sl) == 1 and sl[0]["mac"] == SLAVE_MAC17 and sl[0]["registered"]
          and sl[0].get("SN") == "ZTEGFAKE0001", "slave restored after a daemon restart")
    st_text = open(state).read()
    check("VrDat" not in st_text and "should-not-be-stored" not in st_text,
          "state file has no secrets")

    # 12. resync re-sends the pushes, forget removes the slave
    n0 = len(srv.events)
    ubus("resync", {"mac": SLAVE_MAC17})
    evs = srv.wait(n0 + 4)
    check([e[1] for e in evs[n0:n0 + 4]] == [11, 5, 13, 14], "resync re-sends 11,5,13,14")
    rc, _, _ = ubus("forget", {"mac": SLAVE_MAC17})
    rc2, lst, _ = ubus("list")
    check(rc == 0 and lst["slaves"] == [], "forget removes the slave")
    check(json.load(open(state)) == [], "forget clears the state file")

    def restart_with(extra):
        d = procs.pop()
        d.terminate()
        d.wait(5)
        with open(conf, "a") as f:
            f.write(extra)
        start_daemon()

    zscp_tests(restart_with)


def register(ip, mac, mac17, region, caps):
    cap = {"rpcMethod": "Post", "parameter": {
        "CmdType": "ROOMPON_SLAVE_REPORT_CAP", "MAC": mac17,
        "SlaveApiCapInStr": [NAMES[i] for i in sorted(caps)],
        "BinaryCmptlist": [NAMES[i] for i in SLAVE_BINARY]}}
    post_json(cap, compress="stock", ip=ip)
    br0 = {"rpcMethod": "Post", "parameter": {
        "CmdType": "ROOMPON_SLAVE_REPORT_BR0_ADDRESS", "SN": "ZTEGFAKE" + mac[-4:],
        "BR0_Address": ip, "MAC": mac, "DeviceType": "G1615", "Manufacturer": "ZTE",
        "SoftwareVersion": "V3.0.6P2T2", "InrSoftwareVersion": "V3.0.6P3N4",
        "zscpApiCap": "50 74 98 116", "CpeRegionCode": region}}
    post_json(br0, ip=ip)


def zscp_call(srv, method, mac17, args=None):
    """ubus call in a thread; returns (rc, out, request JSON of the event 17)."""
    n0 = len(srv.events)
    res = {}
    a = {"mac": mac17}
    a.update(args or {})
    th = threading.Thread(target=ubus_async, args=(method, a, res))
    th.start()
    evs = srv.wait(n0 + 1)
    th.join(25)
    rc, out, _ = res.get("r", (1, None, ""))
    ev = evs[n0] if len(evs) > n0 else None
    return rc, out, ev


def slave_entry(mac17):
    rc, lst, _ = ubus("list")
    for e in (lst or {}).get("slaves", []):
        if e["mac"] == mac17:
            return e
    return {}


def zscp_tests(restart_with):
    # 13. ZSCP slave: region code 0 => managed over ZSCP (event 17 / 16)
    z1 = ZscpSlave(Z1_IP, Z1_MAC)
    s1 = SlaveServer(Z1_IP, z1)
    s1.start()
    register(Z1_IP, Z1_MAC, Z1_MAC17, "0", SLAVE_HANDLED)
    s1.wait(4)
    e = slave_entry(Z1_MAC17)
    check(e.get("mgmt") == "zscp" and e.get("mgmt_reason") == "region_code_0" and e.get("zscp"),
          "region code 0 slave is managed over ZSCP: %s/%s" % (e.get("mgmt"), e.get("mgmt_reason")))

    rc, out, ev = zscp_call(s1, "sfu_info", Z1_MAC17)
    req = json.loads(ev[2].decode()) if ev and ev[1] == 17 else {}
    P = req.get("parameter", {})
    check(ev is not None and ev[0] == 2 and ev[1] == 17 and not ev[2].endswith(b"\0"),
          "sfu_info goes out as event 17, type 2, no NUL")
    check("Parameter" not in req and isinstance(req.get("id"), str) and
          P.get("CmdType") == "GET_FSU_INFO" and P.get("MAC") == Z1_MAC and
          isinstance(P.get("SequenceId"), str) and all(isinstance(v, str) for v in P.values()),
          "event 17 body: string id, lowercase parameter, MAC = slave 12 hex upper: %s" % req)
    check(rc == 0 and out and out.get("ok") and out.get("mgmt") == "zscp" and
          out["response"]["result"]["FSUList"]["Num"] == "1", "ubus sfu_info answered over event 16")
    rc, info, _ = ubus("info", {"mac": Z1_MAC17})
    check(rc == 0 and info.get("sfu_info", {}).get("CpuPercent") == "9" and
          info.get("region_code") == 0, "GET_FSU_INFO FSUList cached as sfu_info")

    z1.n_sta = 120          # > 16256 bytes of text: compressed answer
    rc, out, ev = zscp_call(s1, "clients", Z1_MAC17)
    P = json.loads(ev[2].decode()).get("parameter", {}) if ev else {}
    check(P.get("CmdType") == "GET_EX_STA_INFO" and "MAC" not in P,
          "clients = GET_EX_STA_INFO without MAC (MAC there filters a station)")
    lst = (((out or {}).get("response") or {}).get("result") or {}).get("List", [])
    check(rc == 0 and out.get("ok") and len(lst) == 120,
          "compressed event 16 (0x00 + zlib) inflated, %d stations" % len(lst))

    rc, out, ev = zscp_call(s1, "wifi", Z1_MAC17)
    P = json.loads(ev[2].decode()).get("parameter", {}) if ev else {}
    check(P.get("CmdType") == "GET_FSU_WLAN_SSID_INFO", "wifi = GET_FSU_WLAN_SSID_INFO")
    txt = json.dumps(out)
    check(rc == 0 and out.get("ok") and "mock-5" in txt and FAKE_PSK not in txt and '"PWD"' not in txt,
          "wifi answer without PWD")
    rc, info, _ = ubus("info", {"mac": Z1_MAC17})
    e16 = info.get("events", {}).get("16", {})
    check(rc == 0 and "hex" not in e16 and e16.get("len", 0) > 0 and FAKE_PSK not in json.dumps(info),
          "event 16 body not kept in info.events")

    rc, out, ev = zscp_call(s1, "radio", Z1_MAC17)
    P = json.loads(ev[2].decode()).get("parameter", {}) if ev else {}
    check(P.get("CmdType") == "GET_FSU_WLAN_RADIO_INFO" and P.get("RadioType") == "ALL",
          "radio = GET_FSU_WLAN_RADIO_INFO RadioType ALL")
    check(rc == 0 and out.get("ok") and len(out["response"]["result"]["FSUList"]["radioinfo"]) == 2,
          "radio answer passed through")

    z1.fail_next = True
    rc, out, ev = zscp_call(s1, "sfu_info", Z1_MAC17)
    check(rc == 0 and out and out.get("ok") is False and out.get("response") and
          "Status -1" in out.get("error", ""), "Status -1 answer reported as not ok")

    n0 = len(s1.events)
    rc, out, _ = ubus("reboot", {"mac": Z1_MAC17})
    check(rc != 0, "reboot refused over ZSCP (no such op)")
    rc, out, _ = ubus("mf", {"mac": Z1_MAC17, "cmd": "GET_SFU_INFO"})
    check(rc != 0, "mf passthrough refused for a ZSCP slave")
    rc, _, _ = ubus("set_wifi", {"mac": Z1_MAC17, "params": {"SSIDIndex": "1", "SSID": "x"}})
    check(rc != 0, "set_wifi refused (allow_wifi_set 0)")
    time.sleep(1)
    check(len(s1.events) == n0, "nothing sent for refused calls")

    # 14. region 410 slave that never answers MF: falls back to ZSCP after 2 misses
    z2 = ZscpSlave(Z2_IP, Z2_MAC)
    s2 = SlaveServer(Z2_IP, z2)
    s2.start()
    register(Z2_IP, Z2_MAC, Z2_MAC17, "410", SLAVE_HANDLED)
    s2.wait(4)
    e = slave_entry(Z2_MAC17)
    check(e.get("mgmt") == "mf", "region 410 slave starts on MF")
    for i in range(2):
        rc, out, ev = zscp_call(s2, "sfu_info", Z2_MAC17)
        check(ev and ev[1] == 31 and out and out.get("error") == "timeout",
              "MF request %d unanswered" % (i + 1))
    e = slave_entry(Z2_MAC17)
    check(e.get("mgmt") == "zscp" and e.get("mgmt_reason") == "mf_unanswered",
          "switched to ZSCP after 2 unanswered MF requests: %s" % e.get("mgmt_reason"))
    rc, out, ev = zscp_call(s2, "sfu_info", Z2_MAC17)
    check(ev and ev[1] == 17 and rc == 0 and out.get("ok"), "then sfu_info goes over ZSCP")
    # an MF answer (event 32) brings it back to MF
    send_event(32, json.dumps({"result": {"Status": "0", "CmdType": "GET_SFU_INFO",
                                          "SequenceId": "0"}}).encode(), Z2_IP, Z2_MAC)
    time.sleep(0.5)
    check(slave_entry(Z2_MAC17).get("mgmt") == "mf", "an event 32 marks MF alive again")

    # 15. set_wifi over ZSCP (allow_wifi_set 1): SET_FSU_WLAN_SSID_INFO, all strings
    restart_with("\toption allow_wifi_set '1'\n")
    e = slave_entry(Z1_MAC17)
    check(e.get("mgmt") == "zscp", "region 0 slave still on ZSCP after a restart (state file)")
    n0 = len(s1.events)
    rc, out, _ = ubus("set_wifi", {"mac": Z1_MAC17, "params": {"SSIDIndex": "1", "PWD": FAKE_PSK}})
    check(rc != 0 and len(s1.events) == n0, "PWD without ENCRYPT refused before sending")
    rc, out, ev = zscp_call(s1, "set_wifi", Z1_MAC17, {"params": {
        "SSIDIndex": 1, "SSID": "new-ssid", "ENCRYPT": "3", "PWD": FAKE_PSK,
        "SSIDAdvertisementEnabled": True}})
    req = json.loads(ev[2].decode()) if ev and ev[1] == 17 else {}
    P = req.get("parameter", {})
    check(P.get("CmdType") == "SET_FSU_WLAN_SSID_INFO" and P.get("SSIDIndex") == "1" and
          P.get("SSIDAdvertisementEnabled") == "true" and P.get("PWD") == FAKE_PSK and
          isinstance(req.get("id"), str) and all(isinstance(v, str) for v in P.values()),
          "set_wifi = SET_FSU_WLAN_SSID_INFO, values as strings")
    check(rc == 0 and out and out.get("ok") and FAKE_PSK not in json.dumps(out),
          "set_wifi answered over event 16")


try:
    main()
finally:
    for p in reversed(procs):
        p.terminate()
        try:
            p.wait(3)
        except Exception:
            p.kill()
    log = os.path.join(WORK, "roompond.log")
    if os.path.exists(log):
        text = open(log).read()
        check("secret" not in text and "should-not-be-stored" not in text,
              "log has no masked values")
print("%d failure(s)" % fails)
sys.exit(1 if fails else 0)
