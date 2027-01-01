# AudioWire troubleshooting

## The phone cannot find the PC

Run AudioWire on Windows, connect both devices to your home network, and permit Local Network access in iPhone Settings. Guest Wi-Fi and wireless client isolation often prevent devices talking to each other. Scan the QR code, or enter the address displayed by the PC app, instead of waiting for the list.

The iPhone and PC may be on different subnets, for example Wi-Fi on one and wired on the other. AudioWire looks for the PC on both, as long as your router passes traffic between them. If the router blocks it, no connection method works until you allow the iPhone to reach the PC on TCP and UDP.

The installer creates app-specific inbound TCP/UDP rules for Private networks, accepting only private (home) addresses. A portable build has not installed those rules. Windows Firewall may prompt on first launch. Use a trusted Private network; do not disable the firewall.

Tap **Scan QR code** in the iPhone app and point it at the PC. It needs Camera access, which you can turn on under **Settings > iPhone permissions**. The iPhone Camera app works too: opening its AudioWire link selects the address and supplies the code. The code expires after two minutes. No online QR service is involved.

## Pairing fails

Enter the current six digits, including leading zeroes. After five exchanges, or after two minutes, click **Show a new code** on the PC. If an already paired device reports that its identity changed, forget the saved device and pair again.

An active PC accepts only one phone. Disconnect the current phone before connecting another.

## PC sound still plays on the PC

Without the AudioWire driver, speaker mode captures the normal Windows output. That output still plays locally. With a validated driver installed, select **AudioWire Speaker** in the desired application's audio settings, or explicitly enable **Use iPhone for all PC sound**.

## A call app cannot use the iPhone microphone

A normal Windows input device requires the AudioWire kernel driver. Source code or the Windows executable alone does not install one. Install only a validated signed package, or use an isolated developer VM for a test-signed candidate. Managed PC policy may block installation. Upgrading or removing the driver silences all sound on the PC for a few seconds, because Windows' audio services have to let go of the old one. If it still asks for a restart, the old driver stays in use until then.

If the phone's microphone permission was declined, enable it in iPhone Settings and select microphone or speakerphone mode again.

## Sound stops after switching apps or locking the iPhone

Check **Keep playing in the background** and **Reconnect automatically** in AudioWire settings. Another app using the microphone or camera can interrupt AudioWire even when background playback is enabled. Finish using the other app and return to AudioWire. If the phone shows **iPhone audio paused**, tap **Resume audio**. You can keep the existing pairing.

If the sound stops again, send diagnostics after the interruption and note which direction stopped. Compare the phone's counters before and after the event. **Interruptions** count system notices. **Render stalls** and **input stalls** count missing audio callbacks. **Audio stall reconnects** count attempts to recover missing PC audio packets or repeated send errors. These counters persist across reconnects until the app quits. An increase in audio starts alone can also come from a mode or route change.

## Audio breaks up

Prefer a strong 5 GHz network. Start with Balanced quality. Increase the latency/stability reserve in Settings if needed; it moves in steps of 5 ms from 10 ms, and all the way left is automatic. Max quality sends PCM and needs more bandwidth. Low-power or hot iPhones use the voice preset.

### Capture a cutout

1. While still connected, tap **Send diagnostics** on the iPhone’s connected screen or in Settings. The phone sends one report directly to the connected PC over the encrypted control channel. It includes the audio route name, settings and counters. It excludes audio recordings, pairing codes and keys.
2. Wait for the PC to confirm receipt. On Windows, select **Copy both reports** on the connected screen or in Settings. This copies the phone snapshot and the PC snapshot taken at receipt. Note who heard the cutout and when.
3. If the PC needs an update or receipt times out, **Copy diagnostics** still works on each device. A new send replaces the previous pair of reports. The PC keeps the latest pair in memory until the app closes, another phone connects or you forget that phone.

Compare changes during active playback. The capture counters start when the audio device starts. Network and peak counters restart with each connection.

**Decoded** measures the signal before volume and limiting. Compressed audio can overshoot even if the original signal stayed within range. Check **Output before device conversion** for any samples still above full scale. The limiter uses one gain for both channels and does not add another audio block.

On Windows, individual clock corrections are normal. They compensate for small differences between the capture device and the app timer. Look for empty ticks, partial ticks and large trims during continuous sound. Microphone overruns can accumulate when a recorder stops reading but AudioWire keeps feeding the driver. Compare two snapshots while the same recording is running.

- **PC sound on the iPhone** — Check the Windows speaker ring for empty or partial ticks, dropped frames and WASAPI discontinuities. The phone can receive a valid packet containing silence. A player stopping can also empty the ring.
- **iPhone microphone on the PC** — Check the iPhone for missing or discarded frames and input errors, then check Windows playback stops and microphone driver counters.
- **Either direction** — Compare the longest packet wait with the local network loop and audio callback delays on each device. A long wait can include time the app itself was unable to send or read. Playback dropouts count receiver stops. They miss silence inserted before transmission. Samples above full scale flag possible overload, which sounds harsh on loud peaks.

To compare Wi-Fi priority, change **Settings → Wi-Fi voice priority** on the sending device. Each device controls its own outgoing traffic. Keep quality, reserve, route and location fixed. Start a fresh connection for each run and compare equal periods of continuous playback. “Requested” means the OS accepted the request. The router may handle it differently. To measure the link separately, run `scripts/measure-link.ps1` with the phone and router addresses.

The diagnostics latency is control-channel round-trip time. It does not include the audio pipeline or the speaker-to-microphone path and must not be used to claim the product's acoustic latency target.

## Sound settings do not restore

AudioWire journals previous device selections before changing them and recovers unfinished selections on normal startup after a force-kill. Automatic restoration applies only to devices that AudioWire actually selected. It preserves a different device selected manually by the user. The convenience toggle uses Windows' undocumented PolicyConfig interface; if Windows rejects it, open Sound settings and select the previous speakers/microphone manually.

## Development validation

A simulator cannot prove iPhone echo cancellation. An app test cannot prove a driver is safe. Follow the driver VM test matrix and the physical-device release checks in `docs/IMPLEMENTATION.md`. Copy diagnostics rather than supplying pairing codes, keys or private recordings.
