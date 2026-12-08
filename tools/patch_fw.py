#!/usr/bin/env python3
"""patch_fw.py - make the IPTV tiles of a Tocomsat Duplo Lite HD2 (firmware
LITE_HD2_1.80) use your own server, and remove the SIM-card requirement.

  patch_fw.py <flash image in> <flash image out> --host iptv.example.com[:port]
              [--quiet] [--menu] [--keep-settings] [--settings-guard] [--autolive]
              [--version N.NN] [--trim-settings] [--translator FILE]
              [--devloader FILE] [--iptv-settings] [--tls FILE] [--remote-import]

  --quiet  stop the background threads that poll the old service's servers
           (including a remote-commanded UDP sender) and the endless tuner
           retries (module m6)
  --menu   IPTV-first interface: boot into the main menu, focus on LIVE IPTV,
           hide the satellite "Instalacao" tile, no "Sem sinal" popup; tiles
           renamed Filmes / TV Ao Vivo / Series and rearranged (IPTV along the
           bottom, settings on the sides, Midia Center hidden)
  --autolive  go straight to live TV: after boot, once the network is up, the
           box enters LIVE IPTV by itself (once per boot); LIVE IPTV starts
           playing channel 1 on entry; CH+/CH- zap while watching
  --trim-settings  remove the satellite and card-sharing items from the two
           settings pages: Utilitarios keeps Versao, Preferencia, AV, factory
           reset, USB update, network update; Ajuste de Sistema keeps Timer,
           Bloqueio, Data e Hora, Configuracao de Ethernet
  --translator FILE  put the in-box Xtream translator into the firmware (FILE =
           inbox/build/xt.bin, built with inbox/build.sh xt 8824e918). LIVE IPTV
           then gets its channel list, categories and stream addresses straight
           from the provider compiled into that file; no translating server.
  --iptv-settings  turn the "Proxy de Rede" sub-menu of Configuracao de
           Ethernet into "IPTV": Servidor IPTV, Usuario, Senha, Formato, typed
           with the on-screen keyboard and kept by the firmware's settings
           store. The translator reads them (FORMAT.md section 54).
  --devloader FILE  developer builds only: add inbox/build/devload.bin, which
           re-fetches the translator from the developer PC whenever "Ajuste de
           Sistema" is opened. Never for a public image.
  --version N.NN  replace the "1.80" of the firmware's version text
           (LITE_HD2_1.80), same length, e.g. 2.01. It is what the box shows
           as "STB version"; nothing compares it.
  --settings-guard  a settings checksum mismatch at start-up no longer resets every setting
  --keep-settings  set the main header's "keep database and settings" flag
           (+0x57): once this image is in flash, later updates done from the
           box's own menu copy the user database and settings instead of
           blanking them (FORMAT.md section 36)

The input is a full 16 MiB flash image of the box (your own dump). Only the
main application module (m9), and with --quiet the DVB module (m6), change; every checksum is recomputed. Each
patch checks the original bytes first and refuses an image it does not know.
Run with `python3 -I`. Details: FORMAT.md sections 16 and 21.
"""
import argparse, json, os, re, struct, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lth  # noqa: E402
from menu_layout import MENU_LAYOUT  # noqa: E402

M9_BASE = 0x83C18000
OLD_HOST = b"http://ws.pagosdosgauchos.info"

# (address, path) of the three server address strings the tiles use
URLS = [(0x843087E0, b"/api/tv?a="), (0x8430A294, b"/api/categories?a="), (0x8430A31C, b"/api/vod?a=")]

# "Atualizacao por Rede": prefix the request token is appended to (FORMAT.md section 33)
UPDATE_ADDR = 0x87FDDBEC
UPDATE_OLD = b"http://down.ensinoadistanciaunig.com:2082/live/a="
UPDATE_SLOT = 52            # bytes up to the next string
UPDATE_PATH = b"/api/fw?a="

# Flash ranges a used box has written to (object store, user DB, SYS settings; an unidentified block at
# 0xF82000; settings sector and journal). 0xF80000 (magic) and 0xF83000 (file CRC) are kept.
BLANK_RANGES = [(0xE44000, 0xED2000), (0xF81000, 0xF83000), (0xF84000, 0x1000000)]

# FORMAT.md section 68: the Kartina TV app (Network-app objects 0x18-0x1F). With its eight object-table slots
# zeroed nothing can create its screens, and its code becomes free room. The room is filled with `break`
# instructions so that any forgotten path into it stops with an exception instead of running stale code.
KARTINA_SLOTS = [(0x83C83584 + 4 * i, d, 0, "Kartina TV screens removed from the object table" if i == 0 else "")
                 for i, d in enumerate((0x840D3614, 0x840D3800, 0x840D3CD4, 0x840D3350,
                                        0x840D4050, 0x840D4758, 0x840D4A2C, 0x840D4BD0))]
KARTINA_BASE, KARTINA_END = 0x881CA498, 0x881E05B4
BREAK = 0x0000000D


def patch_free_kartina(m9: bytearray):
    done = patch_words(m9, M9_BASE, KARTINA_SLOTS)
    lo, hi = KARTINA_BASE - M9_BASE, KARTINA_END - M9_BASE
    if struct.unpack_from("<2I", m9, lo - 8) != (0x03E00008, 0x27BD0028) or struct.unpack_from("<I", m9, hi)[0] != 0x27BDFFE8:
        sys.exit("unknown firmware: the Kartina block is not where expected")
    m9[lo:hi] = struct.pack("<I", BREAK) * ((hi - lo) // 4)
    return done + ["0x%08x  %d bytes of Kartina TV code replaced by break instructions (free room)" % (KARTINA_BASE, hi - lo)]


VERSION_ADDR = 0x83C6C894
VERSION_OLD = b"LITE_HD2_1.80\0"

MOVE_V0_ZERO = 0x00001021   # addu v0, zero, zero
LI_V0_1 = 0x24020001        # addiu v0, zero, 1
JAL_STATUS = 0x0CE9D460     # jal 0x83a75180  security status (4 = no card)
JAL_CARD = 0x0CE9ED5F       # jal 0x83a7b57c  "card present" flag getter
# (address, original instruction, new instruction, what it does)
CODE = [
    (0x88282DA0, JAL_STATUS, MOVE_V0_ZERO, "main menu: tiles open without a card"),
    (0x88236298, JAL_CARD, LI_V0_1, "Pipoca Vod/Series: list loads without a card"),
    (0x88094498, JAL_STATUS, MOVE_V0_ZERO, "popups: no 'Security Error (n)' text"),
    (0x8828588C, JAL_STATUS, MOVE_V0_ZERO, "second menu: same check"),
    # Request token (FORMAT.md sections 41-43): the stock routine XORs the text
    # with the key and the result is then used as a C string, so a character
    # equal to its key byte cut the request short. Now such a byte is left
    # as it is (the server sees a NUL there after decoding and restores it).
    (0x88232578, 0xA2040000, 0x00E4200A, "request token: no more cut-off requests (1/4)"),
    (0x8823257C, 0x1443FFEE, 0x26100001, "  (2/4)"),
    (0x88232580, 0x26100001, 0x1443FFED, "  (3/4)"),
    (0x88232584, 0x8FBF0014, 0xA204FFFF, "  (4/4)"),
]


M6_BASE = 0x839CD400
JAL_NETUP = 0x0CD1CA9E      # jal 0x83472a78  "network is up?"
# FORMAT.md section 27
QUIET = [
    (0x83A7D044, JAL_NETUP, MOVE_V0_ZERO, "DNet thread: never polls ufogrupo.info / never sends UDP"),
    (0x83A7588C, 0x8F823700, MOVE_V0_ZERO, "tuner thread: no lock polls, retunes, DiSEqC, LNB re-arm"),
    (0x83A7BA60, JAL_NETUP, MOVE_V0_ZERO, "MNet thread idle"),
    (0x83A7E634, JAL_NETUP, MOVE_V0_ZERO, "EmIS/ASK47 threads idle"),
    (0x83A8921C, JAL_NETUP, MOVE_V0_ZERO, "newcamd/CCcam clients see the network as down"),
]
# FORMAT.md section 28
MENU = [
    (0x88283978, 0xAFA20010, 0x24110005, "main menu opens with the focus on LIVE IPTV (1/4)"),
    (0x8828397C, 0x24020001, 0xA0510003, "  (2/4)"),
    (0x88283980, 0x0A0A0D48, 0x0A0A0D45, "  (3/4)"),
    (0x88283984, 0xA3822045, 0xA3912045, "  (4/4)"),
    (0x88283348, 0xA2600003, 0xA2630003, "Instalacao tile cannot be reached"),
    (0x8828372C, 0x261022A4, 0x261022A8, "Instalacao tile is not drawn (1/4)"),
    (0x88283740, 0x00008821, 0x24110001, "  (2/4)"),
    (0x86430F54, 0x00020002, 0x00040002, "  (3/4) big icon hidden"),
    (0x864311BC, 0x00020000, 0x00040000, "  (4/4) big label hidden"),
    (0x87FF0354, 0x09FFB75B, 0x09FFC54D, "start-up ends in the main menu (1/2)"),
    (0x87FF0358, 0x00001021, 0x24120001, "  (2/2)"),
    (0x87FF2494, 0x0DFFE1B6, 0x00000000, "no 'Sem sinal' popup (tuner status)"),
    (0x88098950, 0x0DFFE1B6, 0x00000000, "no 'Sem sinal' popup (channel replay)"),
]


# FORMAT.md section 38. Two small routines in the unused tail of m9's text.
ROUTINE_TRIGGER = 0x88297D30    # main-menu timer: when the network has been up for ~2 s, press OK on LIVE IPTV, once
ROUTINE_ZAP = 0x88297DA4        # player key hook: CH+/CH- -> channel number + OK
TRIGGER_WORDS = [
    0x93822046, 0x2C43000A, 0x10600018, 0x00000000, 0x27BDFFE0, 0xAFBF001C, 0xAFA40010, 0x0CD1CA9E,
    0xAFA50014, 0x1040000F, 0x93822046, 0x24420001, 0x2C43000A, 0x1460000B, 0xA3822046, 0x240200FF,
    0xA3822046, 0x24020005, 0x3C038103, 0xA0622277, 0x24040012, 0x00002821, 0x8FA60010, 0x0E0A0ACE,
    0x8FA70014, 0x8FBF001C, 0x27BD0020, 0x03E00008, 0x24020200,
]
ZAP_WORDS = [
    0x2488FF70, 0x2D090002, 0x11200018, 0x8F891D60, 0x15200016, 0x3C0A80B7, 0x8149ADF4, 0x15200013,
    0x8D49AE7C, 0x15200011, 0x8F8B1B20, 0x8F8C1B2C, 0x15000007, 0x00000000, 0x258C0002, 0x016C482A,
    0x11200006, 0x00000000, 0x10000004, 0x240C0001, 0x1D800002, 0x00000000, 0x01606021, 0x19800003,
    0x00000000, 0xAD4CACD4, 0x24040012, 0x0A08FC14, 0x00000000,
]
AUTOLIVE = (
    [(0x882422A8, 0xAC400010, 0xAC430010, "LIVE IPTV plays channel 1 on entry instead of waiting in the list")]
    + [(ROUTINE_TRIGGER + 4 * i, 0, w, "trigger routine" if i == 0 else "") for i, w in enumerate(TRIGGER_WORDS)]
    + [(0x87FDD1A4, 0x88282AFC, ROUTINE_TRIGGER, "main-menu timer handler -> trigger routine")]
    + [(ROUTINE_ZAP + 4 * i, 0, w, "zap routine" if i == 0 else "") for i, w in enumerate(ZAP_WORDS)]
    + [(0x8430B644, 0x8823F050, ROUTINE_ZAP, "player key handler -> zap routine")]
)


# FORMAT.md section 40. Settings pages: widget record +0xc word 0x00010004 ->
# 0x00100004 makes a tile undrawn; navigation limits are immediates.
_HID = (0x00010004, 0x00100004)
TRIM = [
    (0x864418B0, 0x0000059F, 0x0000045E, "Utilitarios: slot 5 shows 'Atualizacao por Rede!' (label)"),
    (0x86441860, 0x805FD67C, 0x805FD684, "  small icon"),
    (0x86441C7C, 0x0000059F, 0x0000045E, "  focused label"),
    (0x86441C2C, 0x805FD6AC, 0x805FD6B4, "  focused icon"),
    (0x87FDD744, 0x88285ACC, 0x88285B6C, "  OK on slot 5 opens the network update"),
    (0x86441FA0, *_HID, "  CA Setting tile not drawn"),
    (0x86441FCC, *_HID, "  BISS tile not drawn"),
    (0x86441FF8, *_HID, "  last tile not drawn"),
    (0x882859BC, 0x2403000A, 0x24030006, "  navigation limited to 6 tiles"),
    (0x882859C8, 0x24030009, 0x24030007, ""),
    (0x882859E8, 0x24020008, 0x24020004, ""),
    (0x88285B98, 0x24020007, 0x24020005, ""),
    (0x88285A24, 0x28440009, 0x28440006, ""),
    (0x88285A58, 0x24020008, 0x24020005, ""),
    (0x8643AA10, *_HID, "Ajuste de Sistema: Gerenciador de Canal not drawn"),
    (0x8643AA3C, *_HID, "  Editor de Canal not drawn"),
    (0x8643AA68, *_HID, "  Tipo Favorito not drawn"),
    (0x8643AA94, *_HID, "  Instalacao de Canal not drawn"),
    (0x8643AAC0, *_HID, "  Deletar Todos os Canais not drawn"),
    (0x882850D4, 0x2403000A, 0x24030004, "  navigation limited to 4 tiles"),
    (0x882850E0, 0x24030009, 0x24030005, ""),
    (0x88285100, 0x24020008, 0x24020002, ""),
    (0x882852F0, 0x24020007, 0x24020003, ""),
    (0x88285144, 0x28440009, 0x28440004, ""),
    (0x88285178, 0x24020008, 0x24020003, ""),
]


# FORMAT.md sections 47-50. The translator lives in the code of the BitTorrent
# screens, which nothing can open any more; four calls of the firmware's fetch
# helper are pointed at its first function.
TRANSLATOR_BASE, TRANSLATOR_END = 0x8824E918, 0x8825631C
JAL_HTTP_GET = 0x0E08D04D                    # jal 0x88234134
JAL_TRANSLATOR = 0x0C000000 | ((TRANSLATOR_BASE & 0x0FFFFFFF) >> 2)
TRANSLATOR_CALLS = [
    (0x882389F0, JAL_HTTP_GET, JAL_TRANSLATOR, "live list fetch (category picked) -> translator"),
    (0x88238AC0, JAL_HTTP_GET, JAL_TRANSLATOR, "live list fetch -> translator"),
    (0x88234A78, JAL_HTTP_GET, JAL_TRANSLATOR, "stream address lookup -> translator"),
    (0x8823493C, JAL_HTTP_GET, JAL_TRANSLATOR, "category list fetch -> translator"),
    (0x88234CB4, JAL_HTTP_GET, JAL_TRANSLATOR, "film/series list fetch -> translator"),
]
# FORMAT.md sections 60-62: two more entry points, whose addresses come from
# the map file that inbox/build.sh writes next to the binary.
TRANSLATOR_ENTRIES = [
    (0x88237AB4, 0x0E08D36B, "season_popup", "open season popup -> translator (asks the series' seasons first)"),
    (0x88236D38, 0x0E085E69, "season_fetch", "season request -> translator (answered from memory)"),
]


def translator_entries(path: str):
    names = {}
    with open(os.path.splitext(path)[0] + ".map") as f:
        for line in f:
            part = line.split()
            if len(part) == 3 and part[0] == "func":
                names[part[1]] = int(part[2], 16)
    if [names.get(n) for n in ("hook", "season_popup", "season_fetch")] != [TRANSLATOR_BASE, TRANSLATOR_BASE + 8, TRANSLATOR_BASE + 16]:
        sys.exit("translator map: the entry points are not the jump table at the start of the region")
    return [(site, old, 0x0C000000 | ((names[name] & 0x0FFFFFFF) >> 2), note)
            for site, old, name, note in TRANSLATOR_ENTRIES]


def patch_translator(m9: bytearray, path: str):
    with open(path, "rb") as f:
        blob = f.read()
    room = TRANSLATOR_END - TRANSLATOR_BASE
    if len(blob) > room or len(blob) % 4:
        sys.exit("translator is %d bytes; the region holds %d" % (len(blob), room))
    w = struct.unpack_from("<6I", blob, 0)
    if any(x >> 26 != 2 for x in w[0::2]) or any(w[1::2]):
        sys.exit("translator file does not start with its three-entry jump table; wrong file?")
    off = TRANSLATOR_BASE - M9_BASE
    m9[off:off + room] = blob + bytes(room - len(blob))
    return ["0x%08x  translator, %d bytes (region of %d cleared)" % (TRANSLATOR_BASE, len(blob), room)] \
        + patch_words(m9, M9_BASE, TRANSLATOR_CALLS + translator_entries(path))


DEVLOADER_BASE, DEVLOADER_END = 0x881DC000, 0x881E05B4   # tail of the freed Kartina block; see inbox/devload.c
DEVLOADER_SLOT = (0x87FDD604, 0x88284E64, DEVLOADER_BASE, "Ajuste de Sistema OnCreate -> developer loader")


def patch_devloader(m9: bytearray, path: str):
    with open(path, "rb") as f:
        blob = f.read()
    room = DEVLOADER_END - DEVLOADER_BASE
    if len(blob) > room or len(blob) % 4 or struct.unpack_from("<I", blob, 0)[0] >> 16 != 0x27BD:
        sys.exit("developer loader: wrong file or too big (%d bytes, room %d)" % (len(blob), room))
    off = DEVLOADER_BASE - M9_BASE
    if m9[off:off + len(blob)] != struct.pack("<I", BREAK) * (len(blob) // 4):
        sys.exit("developer loader: its place is not free (needs --free-kartina, and a smaller HTTPS client)")
    m9[off:off + len(blob)] = blob
    return ["0x%08x  developer loader, %d bytes  ** NOT FOR RELEASE **" % (DEVLOADER_BASE, len(blob))] \
        + patch_words(m9, M9_BASE, [DEVLOADER_SLOT])


# The update page's two fetches go through the HTTPS client (FORMAT.md sections 73-74); both fall back to
# the firmware's own plain-HTTP code when the address is not https.
TLS_CALLS = [(0x88287810, 0x0E08D04D, 8, "update check -> HTTPS client"),
             (0x88286D3C, 0x0E085C05, 16, "update download, opener -> HTTPS client"),
             (0x88286BBC, 0x0E085BA3, 24, "update download, reader -> HTTPS client")]
TLS_SOURCE_OFF, TLS_SOURCE_ROOM = 32, 200
# The web server (module m6) builds its callback table at 0x83be7f24; the request callback becomes the
# HTTPS client's web_hook (entry +240), which serves the phone remote page (FORMAT.md section 87).
WEB_HOOK = KARTINA_BASE + 240
WEB_REMOTE = [(0x83BE7F28, 0x3C0483BF, 0x3C040000 | ((WEB_HOOK + 0x8000) >> 16), "web server: request callback -> remote page hook"),
              (0x83BE7F30, 0x2484855C, 0x24840000 | (WEB_HOOK & 0xFFFF), "  (2/2)")]


def patch_tls(m9: bytearray, path: str, update_url: str = None):
    """inbox/build/tls.bin (HTTPS client) at the start of the freed Kartina block"""
    with open(path, "rb") as f:
        blob = f.read()
    w = struct.unpack_from("<2I", blob, 0)
    if len(blob) % 4 or w[0] >> 26 != 2 or w[1] != 0:
        sys.exit("HTTPS client: the file does not start with its jump table")
    if len(blob) > DEVLOADER_BASE - KARTINA_BASE:
        sys.exit("HTTPS client is %d bytes; the room is %d" % (len(blob), DEVLOADER_BASE - KARTINA_BASE))
    off = KARTINA_BASE - M9_BASE
    if m9[off:off + 4] != struct.pack("<I", BREAK):
        sys.exit("HTTPS client: its place is not free (needs --free-kartina)")
    m9[off:off + len(blob)] = blob
    done = ["0x%08x  HTTPS client, %d bytes" % (KARTINA_BASE, len(blob))]
    for k in (8, 16, 24, 232, 240):
        if struct.unpack_from("<I", blob, k)[0] >> 26 != 2:
            sys.exit("HTTPS client: jump table entry +%d is missing (old tls.bin?)" % k)
    done += patch_words(m9, M9_BASE, [(a, old, 0x0C000000 | (((KARTINA_BASE + k) & 0x0FFFFFFF) >> 2), what)
                                      for a, old, k, what in TLS_CALLS])
    if update_url and update_url.startswith("https://"):
        u = update_url.encode("ascii")
        if len(u) >= TLS_SOURCE_ROOM or any(blob[TLS_SOURCE_OFF:TLS_SOURCE_OFF + TLS_SOURCE_ROOM]):
            sys.exit("HTTPS update address: too long (max %d) or no room in this tls.bin" % (TLS_SOURCE_ROOM - 1))
        m9[off + TLS_SOURCE_OFF:off + TLS_SOURCE_OFF + len(u)] = u
        done.append("0x%08x  update description fetched from %s" % (KARTINA_BASE + TLS_SOURCE_OFF, update_url))
    return done


# FORMAT.md section 54: the proxy sub-menu's rows and labels become the IPTV settings.
IPTV_SETTINGS = [
    (0x83C76368, 0x83C76388, 0x83C763C4, "IPTV settings page: row 1 = server (setting 0x30f)"),
    (0x83C7636C, 0x83C7639C, 0x83C763EC, "  row 2 = user (0x311)"),
    (0x83C76370, 0x83C763B0, 0x83C76400, "  row 3 = password (0x312)"),
    (0x83C76374, 0x83C763C4, 0x83C7639C, "  row 4 = format (0x30e)"),
    (0x83C76378, 0x83C763D8, 0x00000000, "  end of list (the proxy mode row is gone, mode stays off)"),
    (0x83C7637C, 0x83C763EC, 0x00000000, ""),
    (0x83C76380, 0x83C76400, 0x00000000, ""),
    (0x8806AD24, 0x26A418B8, 0x0A01AB5B, "  rows stay editable with the proxy mode off"),
    (0x8806AD28, 0x0E09C858, 0x00000000, ""),
    (0x8806AE68, 0x0E09C858, 0x00000000, "  the IPTV row of the network page is no longer greyed out"),
    (0x87FCF974, 0x87FCF77C, 0x83C6FC74, "  factory defaults of the four fields: empty"),
    (0x87FCF97C, 0x87FCF78C, 0x83C6FC74, ""),
    (0x87FCF98C, 0x87FCF79C, 0x83C6FC74, ""),
    (0x87FCF994, 0x87FCF79C, 0x83C6FC74, ""),
]
# (address, bytes available, old text, new text) - Portuguese UTF-16 strings, rewritten in place
IPTV_LABELS = [
    (0x83C3AA0C, 32, "Proxy de Rede", "IPTV"),
    (0x83C3AAA4, 32, "Socks5 Proxy", "Servidor IPTV"),
    (0x83C3AD78, 36, "Nome do Usu\u00e1rio", "Usuario"),
    (0x83C3AD9C, 40, "Senha de Usu\u00e1rio", "Senha"),
    (0x83C3AA48, 28, "Http Proxy", "Formato"),
]


# Main-menu tile names (Portuguese table: one string serves the tile label, its
# enlarged version and the title).
MENU_LABELS = [
    (0x83C3D4C4, 28, "Pipoca Vod", "Filmes"),
    (0x83C3D468, 24, "LIVE IPTV", "TV Ao Vivo"),
    (0x83C3D4E0, 32, "Pipoca Series", "S\u00e9ries"),
]


# Text in the centre frame of the main menu: the Portuguese string 0x594 ("Midia Center", 15 characters of
# room) is re-pointed to a longer text kept at the end of the translator region (tools/menu_layout.py moves
# and widens the label that shows it).
CENTRE_TEXT = "Lite HD2 Revival"
CENTRE_TEXT_ADDR, CENTRE_TEXT_PTR, CENTRE_TEXT_OLD = 0x882562D0, 0x8699B9C4, 0x83C3CFD4


def patch_centre_text(m9: bytearray):
    t = CENTRE_TEXT.encode("utf-16le") + b"\0\0"
    off = CENTRE_TEXT_ADDR - M9_BASE
    if len(t) > FORMAT_LABEL_ADDR - CENTRE_TEXT_ADDR:
        sys.exit("centre text is too long")
    m9[off:off + len(t)] = t
    return patch_words(m9, M9_BASE, [(CENTRE_TEXT_PTR, CENTRE_TEXT_OLD, CENTRE_TEXT_ADDR, "centre text %r" % CENTRE_TEXT)])


# The "Formato" row of the IPTV page says what may be typed there. Its string (id 0x498, once "Http Proxy",
# 13 characters of room) is re-pointed to a longer text kept right after the centre text.
FORMAT_LABEL = "Formato (m3u8 ou ts)"
FORMAT_LABEL_ADDR, FORMAT_LABEL_PTR, FORMAT_LABEL_OLD = 0x882562F2, 0x8699B5D4, 0x83C3AA48


def patch_format_label(m9: bytearray):
    t = FORMAT_LABEL.encode("utf-16le") + b"\0\0"
    off = FORMAT_LABEL_ADDR - M9_BASE
    if len(t) > TRANSLATOR_END - FORMAT_LABEL_ADDR:
        sys.exit("format label is too long")
    m9[off:off + len(t)] = t
    return patch_words(m9, M9_BASE, [(FORMAT_LABEL_PTR, FORMAT_LABEL_OLD, FORMAT_LABEL_ADDR, "IPTV page: %r" % FORMAT_LABEL)])


# FORMAT.md section 88. A second infrared remote (NEC) next to the original one, with its codes taken from
# the box's settings (imported once from remote.txt on a thumb drive; the code is in inbox/tls.c). The
# firmware accepts one remote ID and turns the command byte into a key through a 0x6c-byte table. Here:
#  - a 0x100-byte table near the end of the translator region: the stock table in its first 0x6c bytes,
#    the rest "no key"; its last byte is where ir_check() puts the second remote's key. The stock table
#    itself stays (two other places use its address);
#  - the call that starts the infrared task gets the new table and its length;
#  - the driver's ID test (m0 0x80345bc4) calls ir_check() (HTTPS client, entry +248) with the ID received:
#    stock ID -> the command as before; ID from the settings -> its key; anything else -> rejected as before;
#  - the firmware's own writes to the "Formato" settings field (0x30e) stop after 15 characters, because
#    the rest of that 256-byte field holds the remote.
M0_BASE = 0x80010000
REMOTE_TABLE_ADDR = 0x882561D0               # ends where the centre text starts
STOCK_TABLE_ADDR, STOCK_TABLE_LEN = 0x83C6D2D0, 0x6C
IR_CHECK_ENTRY = 248


def patch_remote(m9: bytearray, m0: bytearray):
    k = KARTINA_BASE - M9_BASE + IR_CHECK_ENTRY
    if struct.unpack_from("<I", m9, k)[0] >> 26 != 2 or struct.unpack_from("<I", m9, k + 4)[0]:
        sys.exit("remote: the HTTPS client has no ir_check entry at +%d (needs --tls with a current tls.bin)" % IR_CHECK_ENTRY)
    so = STOCK_TABLE_ADDR - M9_BASE
    table = bytes(m9[so:so + STOCK_TABLE_LEN]) + b"\xaa" * (0x100 - STOCK_TABLE_LEN)
    if table[0x0A] != 0x0D or table[0x0D] != 0x12:
        sys.exit("unknown firmware: stock key table not found at 0x%08x" % STOCK_TABLE_ADDR)
    off = REMOTE_TABLE_ADDR - M9_BASE
    if REMOTE_TABLE_ADDR + 0x100 != CENTRE_TEXT_ADDR or any(m9[off:off + 0x100]):
        sys.exit("remote: no free room at 0x%08x (needs --translator, and a translator that ends before it)" % REMOTE_TABLE_ADDR)
    m9[off:off + 0x100] = table
    done = ["0x%08x  key table for two remotes (stock table + one free slot)" % REMOTE_TABLE_ADDR]
    done += patch_words(m9, M9_BASE, [
        (0x87FE3C24, 0x3C0583C7, 0x3C050000 | (REMOTE_TABLE_ADDR + 0x8000) >> 16, "infrared task: table address, high half"),
        (0x87FE3C30, 0x24A5D2D0, 0x24A50000 | (REMOTE_TABLE_ADDR & 0xFFFF), "infrared task: table address, low half"),
        (0x87FE3C34, 0x2406006C, 0x24060100, "infrared task: table length 0x6c -> 0x100"),
        (0x88273600, 0x24060100, 0x2406000F, "setting 0x30e (Formato): writes stop after 15 characters"),
    ])
    done += patch_words(m0, M0_BASE, [
        (0x80345BC4, 0x9783E8B8, 0x0C000000 | ((KARTINA_BASE + IR_CHECK_ENTRY) >> 2) & 0x03FFFFFF, "driver ID test: call ir_check"),
        (0x80345BC8, 0x3063FFFF, 0x00402021, "  with the ID received"),
        (0x80345BCC, 0x10620019, 0x04410000 | (0x80345C3C - 0x80345BD0) >> 2, "  not negative: hand the key on"),
    ])
    return done


# FORMAT.md section 85. At start-up the firmware throws away ALL settings (and writes the defaults to flash)
# when the checksum kept with them does not match. It makes that checksum wrong by itself: saving one group
# of settings rewrites the checksum from RAM, including changes in another group that were never saved; a
# restart before that group is saved then wipes everything (provider, Wi-Fi, picture). With this word the
# test only reports "never written" (stored value 0), so a mismatching store is loaded as it is; the next
# save writes a correct checksum again.
SETTINGS_GUARD = [(0x88272374, 0x0062200A, 0x00602021, "settings: a checksum mismatch no longer resets everything")]


def patch_iptv_settings(m9: bytearray):
    return patch_words(m9, M9_BASE, IPTV_SETTINGS) + patch_labels(m9, IPTV_LABELS)


def patch_labels(m9: bytearray, labels):
    done = []
    for addr, room, old, new in labels:
        off = addr - M9_BASE
        o, n = old.encode("utf-16le") + b"\0\0", new.encode("utf-16le") + b"\0\0"
        if bytes(m9[off:off + len(o)]) != o:
            sys.exit("unknown firmware: label %r not found at 0x%08x" % (old, addr))
        if len(n) > room:
            sys.exit("label %r does not fit" % new)
        m9[off:off + len(o)] = bytes(len(o))
        m9[off:off + len(n)] = n
        done.append("0x%08x  label %r -> %r" % (addr, old, new))
    return done


def patch_words(mod: bytearray, base: int, table):
    done = []
    for addr, old, new, what in table:
        off = addr - base
        if struct.unpack_from("<I", mod, off)[0] != old:
            sys.exit("unknown firmware: unexpected word at 0x%08x" % addr)
        struct.pack_into("<I", mod, off, new)
        if what:
            done.append("0x%08x  %08x -> %08x  %s" % (addr, old, new, what))
    return done


def patch_m9(m9: bytearray, host: str, update_url: str = None):
    done = []
    for addr, path in URLS:
        off = addr - M9_BASE
        old = OLD_HOST + path + b"\0"
        new = b"http://" + host.encode("ascii") + path + b"\0"
        if len(new) > len(old):
            sys.exit("host is too long: at most %d characters" % (len(OLD_HOST) - 7))
        if bytes(m9[off:off + len(old)]) != old:
            sys.exit("unknown firmware: server address not found at 0x%08x" % addr)
        m9[off:off + len(old)] = new + b"\0" * (len(old) - len(new))
        done.append("0x%08x  %s  ->  %s" % (addr, old[:-1].decode(), new[:-1].decode()))
    off = UPDATE_ADDR - M9_BASE
    if update_url and update_url.startswith("https://"):
        update_url = None                       # kept in the HTTPS client instead (patch_tls); this slot keeps HOST
    if update_url:
        if not update_url.startswith("http://"):
            sys.exit("--update-url must start with http:// or https://")
        new = update_url.encode("ascii")
    else:
        new = b"http://" + host.encode("ascii") + UPDATE_PATH
    if len(new) > UPDATE_SLOT - 1:
        sys.exit("update address is too long: at most %d characters in all" % (UPDATE_SLOT - 1))
    if bytes(m9[off:off + len(UPDATE_OLD) + 1]) != UPDATE_OLD + b"\0":
        sys.exit("unknown firmware: update address not found at 0x%08x" % UPDATE_ADDR)
    m9[off:off + UPDATE_SLOT] = new + b"\0" * (UPDATE_SLOT - len(new))
    done.append("0x%08x  %s  ->  %s" % (UPDATE_ADDR, UPDATE_OLD.decode(), new.decode()))
    for addr, old, new, what in CODE:
        off = addr - M9_BASE
        if struct.unpack_from("<I", m9, off)[0] != old:
            sys.exit("unknown firmware: unexpected instruction at 0x%08x" % addr)
        struct.pack_into("<I", m9, off, new)
        done.append("0x%08x  %08x -> %08x  %s" % (addr, old, new, what))
    return done


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("image_in")
    ap.add_argument("image_out")
    ap.add_argument("--host", required=True, help="server the tiles will call, plain HTTP")
    ap.add_argument("--update-url", metavar="URL", help="where the network update page looks: an http:// prefix (the box appends a token; default "
                    "http://HOST/api/fw?a=), or with --tls the https:// address of the update description (fw.json)")
    ap.add_argument("--quiet", action="store_true", help="silence background threads (m6)")
    ap.add_argument("--menu", action="store_true", help="IPTV-first menu and start-up (m9)")
    ap.add_argument("--autolive", action="store_true", help="boot into live TV, auto-play, CH+/CH- zap (m9)")
    ap.add_argument("--trim-settings", action="store_true", help="remove satellite/card-sharing items from the settings pages (m9)")
    ap.add_argument("--translator", metavar="FILE", help="in-box Xtream translator binary (inbox/build/xt.bin)")
    ap.add_argument("--iptv-settings", action="store_true", help="on-box IPTV settings page (m9)")
    ap.add_argument("--devloader", metavar="FILE", help="developer loader binary (inbox/build/devload.bin); not for release")
    ap.add_argument("--remote-import", action="store_true", help="accept a second infrared remote whose codes come from remote.txt, kept in the settings (m0, m9; needs --translator and --tls)")
    ap.add_argument("--version", help="version shown by the box, format N.NN (replaces 1.80)")
    ap.add_argument("--blank-user-data", action="store_true",
                    help="for images given to other people: erase the source box's channel database, settings, "
                         "network profile and other box-specific data")
    ap.add_argument("--tls", metavar="FILE", help="HTTPS client binary (inbox/build/tls.bin); needs --free-kartina")
    ap.add_argument("--free-kartina", action="store_true",
                    help="remove the dead Kartina TV app and turn its 90 KiB of code into free room (m9)")
    ap.add_argument("--keep-settings", action="store_true", help="later menu updates keep DB and settings")
    ap.add_argument("--settings-guard", action="store_true", help="do not reset all settings on a checksum mismatch")
    a = ap.parse_args()
    if a.version and not re.fullmatch(r"[0-9]\.[0-9][0-9]", a.version):
        sys.exit("--version must look like 2.01 (one digit, a dot, two digits)")
    with open(a.image_in, "rb") as f:
        img = f.read()
    if any(r[3] is False for r in lth.verify(img, quiet=True)):
        sys.exit("input image fails its own checksums; not touching it")
    with tempfile.TemporaryDirectory() as d:
        lth.unpack(img, d)
        p = os.path.join(d, "main_m9.bin")
        with open(p, "rb") as f:
            m9 = bytearray(f.read())
        layout = [(x, o, n, w if i == 0 else "") for i, (x, o, n, w) in enumerate(MENU_LAYOUT)]
        for line in (patch_m9(m9, a.host, a.update_url)
                     + (patch_words(m9, M9_BASE, MENU) + patch_labels(m9, MENU_LABELS)
                        + ["main menu rearranged (%d words, tools/menu_layout.py):" % len(layout)]
                        + patch_words(m9, M9_BASE, layout) if a.menu else [])
                     + (patch_words(m9, M9_BASE, AUTOLIVE) if a.autolive else [])
                     + (patch_words(m9, M9_BASE, TRIM) if a.trim_settings else [])
                     + (patch_words(m9, M9_BASE, SETTINGS_GUARD) if a.settings_guard else [])
                     + (patch_translator(m9, a.translator) if a.translator else [])
                     + (patch_iptv_settings(m9) if a.iptv_settings else [])
                     + (patch_centre_text(m9) if a.menu else [])
                     + (patch_format_label(m9) if a.iptv_settings else [])
                     + (patch_free_kartina(m9) if a.free_kartina else [])
                     + (patch_tls(m9, a.tls, a.update_url) if a.tls else [])
                     + (patch_devloader(m9, a.devloader) if a.devloader else [])):
            print(line)
        if a.version:
            off = VERSION_ADDR - M9_BASE
            if bytes(m9[off:off + len(VERSION_OLD)]) != VERSION_OLD:
                sys.exit("unknown firmware: version text not found at 0x%08x" % VERSION_ADDR)
            m9[off + 9:off + 13] = a.version.encode()
            print("0x%08x  LITE_HD2_1.80  ->  LITE_HD2_%s" % (VERSION_ADDR, a.version))
        if a.remote_import:               # after the translator and the HTTPS client
            p0 = os.path.join(d, "main_m0.bin")
            with open(p0, "rb") as f:
                m0 = bytearray(f.read())
            for line in patch_remote(m9, m0):
                print(line)
            with open(p0, "wb") as f:
                f.write(m0)
        with open(p, "wb") as f:
            f.write(m9)
        if a.quiet or a.tls:
            p6 = os.path.join(d, "main_m6.bin")
            with open(p6, "rb") as f:
                m6 = bytearray(f.read())
            for line in (patch_words(m6, M6_BASE, QUIET) if a.quiet else []) \
                    + (patch_words(m6, M6_BASE, WEB_REMOTE) if a.tls else []):
                print(line)
            with open(p6, "wb") as f:
                f.write(m6)
        rc = lth.pack(d, a.image_out)
    if rc:
        sys.exit("packed image is inconsistent; do not flash it")
    with open(a.image_out, "rb") as f:
        out = f.read()
    if a.keep_settings:
        L = lth.Layout(out)
        b = bytearray(out)
        b[L.main_hdr + 0x57] = 1
        lth.p32(b, L.main_hdr + 0xFC, lth.crc_mpeg2(b[L.main_hdr:L.main_hdr + 0xFC]))
        out = bytes(b)
        if any(r[3] is False for r in lth.verify(out, quiet=True)):
            sys.exit("header flag change left the image inconsistent; do not flash it")
        with open(a.image_out, "wb") as f:
            f.write(out)
        print("0x%06x  main header +0x57: 00 -> 01  later menu updates keep database and settings" % (L.main_hdr + 0x57))
    if a.blank_user_data:
        # FORMAT.md sections 36, 44, 67: everything a used box wrote. The vendor's own full images have FF there.
        b = bytearray(out)
        for lo, hi in BLANK_RANGES:
            b[lo:hi] = b"\xff" * (hi - lo)
        out = bytes(b)
        if any(r[3] is False for r in lth.verify(out, quiet=True)):
            sys.exit("blanking the user data left the image inconsistent; do not flash it")
        with open(a.image_out, "wb") as f:
            f.write(out)
        print("user data blanked: " + ", ".join("0x%06x-0x%06x" % r for r in BLANK_RANGES))
    diff = [i for i in range(0, len(out), 0x1000) if out[i:i + 0x1000] != img[i:i + 0x1000]]
    print("changed flash range: 0x%x - 0x%x (%d blocks of 4 KiB)" % (diff[0], diff[-1] + 0x1000, len(diff)))


if __name__ == "__main__":
    main()
