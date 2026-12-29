# Local API, version 1

The page on the speaker is only one client of this API. A phone or desktop app can use the same calls.
There is no account and no cloud: anyone on the same network can use it.

## Finding the speakers

- mDNS service `_sharpstereo._tcp`, with TXT records for id, role and API version. Host names: `sharpstereo-4f2k.local` for the first speaker, `sharpstereo-4f2k-2.local` for the second, with the pair's own characters. Older pairs have none: `sharpstereo.local` and `sharpstereo-2.local`. Take the name from `address`.
- On the speakers' own network the first speaker is always `192.168.77.1`.
- Port 80, or 8080 if 80 was taken. The mDNS record has the right one.

`GET /api/v1/info` tells which speaker answered. Send changes to the one with `"role":"leader"`. The other answers `409 not-leader` and its `info` has the address of the leader.

## Rules

- Changes need `Content-Type: application/json`, even with an empty body `{}`. This stops web sites from sending them.
- The `Host` header must be an address, a plain name, or end in `.local`, `.lan`, `.home`, `.home.arpa` or `.internal`.
- A request may be up to 8 KB. Every connection closes after one answer.
- Errors: `{"error":"short-id","message":"English sentence"}`. Use `error` in code.
- `202` means the work has started. Watch `state` for the result.
- Fields can be added within version 1. Ignore those you don't know.

## Reading

| Call | Answer |
| --- | --- |
| `GET /api/v1/info` | product, api, version, id, role, name, address, and on the second speaker leader |
| `GET /api/v1/state` | everything below. Poll it about every 2 seconds |
| `GET /api/v1/networks` | result of the last scan: scanning, seconds_ago, networks[ssid, signal_dbm, secure, supported, 5ghz] |
| `GET /api/v1/report` | tar file with logs and facts, of the speaker you ask |

Fields of `state`:

| Field | Meaning |
| --- | --- |
| `address` | host name of the first speaker, such as `sharpstereo-4f2k.local` |
| `role` | `leader`, `follower`, or `undecided` while two new speakers look for each other |
| `mode` | `local` or `standalone`: what was asked for |
| `network.state` | `home`, `standalone`, `fallback` (own network because home Wi-Fi is unavailable), `connecting`, `offline` |
| `home` | configured, ssid, last_error |
| `standalone` | ssid, default_password |
| `wifi_job` | the last attempt to join a new network: state `none`, `running`, `ok`, `failed`; ssid, seconds_ago, error |
| `other_speaker` | known, online, and when online id, ip, version, in_sync |
| `playing` | `null`, `bluetooth` or `airplay` |
| `sound` | eq_enabled, frequencies_hz, gains_db, max_gain_db, balance, swap, bluetooth_delay_ms, airplay_delay_ms, max_presets, presets[name, gains_db] |
| `problems` | list of `sound-not-working`, `bluetooth-not-connected-to-pair`, `home-wifi-unavailable`, `own-network-failed`, `second-speaker-missing`, `first-speaker-missing`, `different-versions`, `default-password`, `phone-still-connected`, `led-unknown` |

Wi-Fi errors: `wrong-password`, `not-found`, `no-address`, `refused`, `bad-key`, `no-wifi`, `timeout`, `stopped`.

## Changing

| Call | Body |
| --- | --- |
| `POST /api/v1/sound` | any of `eq_enabled`, `gains_db` (9 numbers, -10 to 10), `balance` (-100 left to 100 right), `swap`, `bluetooth_delay_ms` (60 to 500), `airplay_delay_ms` (300 to 2000; 2000 = what the phone asks for; a change disconnects AirPlay), `name` |
| `POST /api/v1/sound/presets` | `{"name":"…","gains_db":[…]}`. Saves an equaliser preset on both speakers. Leave `gains_db` out to save what is set now |
| `DELETE /api/v1/sound/presets` | `{"name":"…"}` |
| `POST /api/v1/mode` | `{"mode":"local"}` or `{"mode":"standalone"}`. `local` during a fallback tries home Wi-Fi at once |
| `POST /api/v1/networks/scan` | `{}` |
| `POST /api/v1/wifi` | `{"ssid":"…","password":"…"}`. Leave `password` out to reuse the saved one, `""` for an open network |
| `DELETE /api/v1/wifi` | `{}`. Forgets the home network and goes standalone |
| `POST /api/v1/standalone` | `{"ssid":"…","password":"…"}` for the speakers' own network |
| `POST /api/v1/identify` | `{"speaker":"this"}` or `{"speaker":"other"}` |
| `POST /api/v1/bluetooth/release` | `{}`. Disconnects the phone and makes the first speaker visible to all phones for 2 minutes |
| `POST /api/v1/role` | `{"role":"leader"}` or `{"role":"follower"}`, for the speaker you send it to |

`wifi` and `standalone` answer `409 second-speaker-offline` when the second speaker would miss the change. Add `"even_if_other_speaker_is_off":true` to go on anyway.

After `mode`, `wifi` and `standalone` the speakers wait 1.5 seconds and then leave their network, so the app loses them. Expect up to two minutes, and look for them on the new network and on their own one. A new home network is saved only after it worked. If it fails, the speakers return by themselves and `wifi_job` has the reason.

Preset names have up to 32 bytes of UTF-8 and there is room for `max_presets`. A name that is taken answers `409 preset-exists`; add `"replace":true` to overwrite it. A full list answers `409 presets-full`. To use a preset, send its `gains_db` to `sound`.

Passwords are never returned. Only the derived Wi-Fi key is stored.
