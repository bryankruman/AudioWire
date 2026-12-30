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

## Audio breaks up

Prefer a strong 5 GHz network. Start with Balanced quality. Increase the latency/stability reserve in Settings if needed; it moves in steps of 5 ms from 10 ms, and all the way left is automatic. Max quality sends PCM and needs more bandwidth. Low-power or hot iPhones use the voice preset.

**Copy diagnostics** tells where the trouble is. "Longest wait for audio" and "Lost by the other device" point to the network; "Playback dropouts" counts the gaps heard on that device. To measure the link itself, run `scripts/measure-link.ps1` on the PC with the iPhone's and the router's addresses: trouble at the iPhone but not at the router is its Wi-Fi connection. A phone that looks for other networks goes quiet for 100 ms or more at a time.

The diagnostics latency is control-channel round-trip time. It does not include the audio pipeline or the speaker-to-microphone path and must not be used to claim the product's acoustic latency target.

## Sound settings do not restore

AudioWire journals previous device selections before changing them and recovers unfinished selections on normal startup after a force-kill. Automatic restoration applies only to devices that AudioWire actually selected. It preserves a different device selected manually by the user. The convenience toggle uses Windows' undocumented PolicyConfig interface; if Windows rejects it, open Sound settings and select the previous speakers/microphone manually.

## Development validation

A simulator cannot prove iPhone echo cancellation. An app test cannot prove a driver is safe. Follow the driver VM test matrix and the physical-device release checks in `docs/IMPLEMENTATION.md`. Copy diagnostics rather than supplying pairing codes, keys or private recordings.
