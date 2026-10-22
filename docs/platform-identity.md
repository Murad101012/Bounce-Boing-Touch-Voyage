# Which platform is this game actually for?

**Corrected 2026-10: the game targets N-Gage 2.0 on Symbian OS 9.x (S60v3),
not the N-Gage QD's Symbian OS 6.1.**

## Evidence

| Observation | Conclusion |
| --- | --- |
| Package is a `.ngage` MIME multipart with a `RetailerInfo` XML | the 2007+ N-Gage **2.0** distribution, not the QD's MMC-era distribution |
| Imports `libc`, `libm`, `libpthread`, `libstdcpp`, `libz` | **Open C** — Symbian OS 7.0+, and 6.1 never had it |
| Imports `runtime`/`ngiutil`/`ArenaEnv` with UID3 `0x20001xxx` | the **N-Gage 2.0 SDK**, whose libraries are not in the 1.0 SDK |
| Built 2008-07-11 | N-Gage 2.0 service era (launched April 2008) |
| EKA2L1 ships `epoc9_n.def` (13,986 names) as its N-Gage export table | "epoc9" = Symbian OS 9.x = the N-Gage 2.0 platform |

## Consequences

1. **The N-Gage QD (RH-29) ROM is the wrong generation.** Its Symbian OS 6.1
   has no Open C and none of the `0x20001xxx` N-Gage 2.0 libraries.
2. **The right reference image is an S60v3 device firmware.** S60v3 firmwares
   were publicly distributed (unlike the N-Gage's device-dumped ROM), and
   EKA2L1 documents the 5320 as "the most maintained and supported device"
   for N-Gage 2.0. The Nokia 5320 is `RM-409`; firmwares `v.03.26` and
   `v.04.13` are on firmware.center.
3. The S60v3 firmware carries `runtime.dll`, `ngiutil.dll`, `arenaenv.dll`
   and `euser.dll` **for the exact generation the game was built against**,
   and it is a normal ROFS/ROFX image that EKA2L1's `rofsdump` extracts.
4. The N-Gage 2.0 platform ran on 240x320-class S60v3 screens
   (5320 / N81 / 5800). The game's *internal* resolution comes from the
   engine and the `.hgr` scene data, not from the device.

## What gets stripped as "online"

`build/sis-game/config.xml` (the Arena `nafSettings` file) is entirely
online-service configuration — update URLs, `snap.bounce.arena.n-gage.com`
game server, Jabber chat services, user profile, heartbeats, downloads,
uploads, rankings, group chat, guided login. It is deleted wholesale.

`build/sis-game/gameinfo.xml` confirms the game itself has
`RankingPossibleFlag=0` and `InvitationPossibleFlag=0` — no online
rankings or invites to preserve.

### One decision needed

The Arena config also carries `BluetoothAckPeriod` / `BluetoothAckTries`,
i.e. the service's **Bluetooth local multiplayer** transport. Local
multiplayer is arguably *gameplay* rather than an online service, so it is
not automatically stripped: it can be kept over LAN/Wi-Fi Direct, or dropped.
This needs an explicit decision.

### Kept

`achievements.xml` (local, game-defined) and `backup_registration.xml`
(Symbian backup) are local and are kept.
