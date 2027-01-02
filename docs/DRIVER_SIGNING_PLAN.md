# AudioWire Windows Driver Signing Plan (Normal Mode)

This plan covers what is required to load AudioWire's virtual speaker and microphone driver (`audiowire.sys`) on Windows 11 in normal mode (`testsigning off`, Secure Boot on, and Hypervisor-Protected Code Integrity / Memory Integrity on) — without weakening host boot security for anti-cheat games like Fortnite.

## 1. Eligibility and account requirements

Windows 11 enforces Microsoft kernel-mode code signing on 64-bit systems. A local self-signed certificate only works in test-signing mode, and **Azure Artifact Signing (formerly Trusted Signing) cannot be used** for kernel-mode drivers or Microsoft Hardware Developer Program enrollment.

To obtain a Microsoft driver signature, you need:

1. **A registered business entity (LLC, corporation, or formally registered sole proprietorship).** Personal Microsoft Accounts cannot enroll in the Windows Hardware Developer Program. If your existing entity (such as Revision Labs) is formally registered, it meets this requirement.
2. **A Microsoft Entra ID (Azure AD) Global Administrator account** tied to that organization.
3. **A D-U-N-S number** (recommended for automated business verification in Partner Center; manual business verification is available without one but takes longer and requires entity documentation).
4. **An Extended Validation (EV) Code Signing Certificate** issued to that exact legal entity by a Microsoft-approved Certificate Authority, with the private key stored on a FIPS 140-2 Level 2+ hardware token or cloud HSM (CA/Browser Forum rules cap validity at 1 year per issuance; multi-year subscriptions re-issue annually):
   - **Certum EV (SimplySign cloud HSM):** ~$285–$299/yr (~$230–$245/yr on multi-year bundles; no physical USB shipping delay).
   - **Sectigo EV (via authorized reseller):** ~$279–$300/yr (~$410–$498/yr direct; USB token).
   - **SSL.com EV:** ~$349/yr direct (~$249/yr on a 3-year plan; USB token or eSigner cloud).
   - **DigiCert EV:** ~$550–$699/yr direct.
5. **Partner Center Hardware Developer Program approval:** Sign in with the Entra ID Global Admin, download and sign Microsoft's `SignableFile.bin` using your EV certificate (`signtool sign /fd sha256 ...`), upload the signed file under **Manage certificates**, and complete the business verification questionnaire emailed to the Global Admin mailbox. Approval typically takes several days to two weeks.

## 2. Current technical readiness of `audiowire.sys`

Verified against `build/driver/x64/Release/audiowire-test-signed/` using Windows Kits `10.0.28000.0` on January 1, 2027:

| Check | Result | Notes |
|---|---|---|
| `InfVerif /h` (WHQL rules) | **Pass** | `INF is VALID` (0 errors/warnings) |
| `InfVerif /u` (Universal) | **Pass** | `INF is VALID` |
| `InfVerif /w` (Windows Driver) | **Pass** | `INF is VALID` |
| `InfVerif /h /rulever vnext` (10.0.33000) | **Pass** | `INF is VALID` |
| `ApiValidator -StrictCompliance:true` | **Pass** | `audiowire.sys` is Universal (all imports permitted) |
| PE sections and NX (`dumpbin /headers`) | **Pass** | Section alignment `0x1000`, `NX compatible` (`0x4160`), zero `W+X` sections |
| Kernel pool allocations | **Pass** | `ExAllocatePool2(POOL_FLAG_NON_PAGED / POOL_FLAG_PAGED, ...)` throughout (non-executable by default) |
| `/INTEGRITYCHECK` PE flag | **Missing** | `DLL characteristics` is `0x4160` (lacks `0x0080 Force Integrity`) |
| `DriverTargetPlatform` in `audiowire.vcxproj` | **Needs update** | Currently `Desktop`; switch to `Universal` so WDK enforces Universal/DCH compliance at build time |
| `[SignatureAttributes]` in `audiowire.inx` | **Must remove for attestation** | Lines 25–33 declare `DRMLevel=1300` and `PETrust=true` (inherited from SysVAD). Attestation signing does not grant PE/DRM trust levels and can reject or strip submissions carrying them; AudioWire does not handle Protected Media Path/DRM audio. |

## 3. Signing tracks: Attestation vs. WHQL (HLK)

| Dimension | Track A: Attestation Signing | Track B: WHQL / WHCP Certification (HLK) |
|---|---|---|
| **Best for** | Personal/normal-mode Windows 11 use first; fast iteration | Public release, Windows Update, Windows Server, maximum anti-cheat trust |
| **Submission input** | `.cab` containing architecture subfolder (e.g. `amd64\audiowire.sys`, `.inf`, `.pdb`), EV-signed | `.hlkx` test results package from Windows HLK Controller + Client, EV-signed |
| **Turnaround** | Minutes to a few hours after Partner Center approval | Days (HLK test setup, run, filter/errata triage, submission) |
| **Loads with `testsigning off` + Secure Boot + HVCI** | Yes (Windows 10/11 desktop, once HVCI-tested) | Yes (Windows 10/11 desktop + Windows Server) |
| **Windows Update / Certified logo** | No | Yes |
| **Anti-cheat (Easy Anti-Cheat / Fortnite) risk** | Loads under Windows Code Integrity, but anti-cheats can still scrutinize non-WHQL custom drivers; must be tested live | Highest trust level with kernel anti-cheats |

## 4. Concrete preparation steps (in order)

1. **Before purchasing anything (zero cost):**
   - Clean up `driver/audiowire.inx` (remove unused `SignatureAttributes.DRM` / `DRMLevel=1300` / `SignatureAttributes.PETrust` inherited from SysVAD) and remove unused `IDrmAudioStream` boilerplate if desired.
   - Update `driver/audiowire.vcxproj`: set `<DriverTargetPlatform>Universal</DriverTargetPlatform>`, add `/INTEGRITYCHECK` to `<Link>`, verify Spectre mitigations, rebuild x64 + ARM64, and re-run `InfVerif /h` and `ApiValidator`.
   - Run **HVCI (Memory Integrity) + Driver Verifier Code Integrity checks** inside the Windows 11 test VM (`verifier /flags 0x02000000` / standard + Code Integrity checks, plus sleep/resume and 24-hour stability cycling) so there are no surprises after signing.
2. **Account & certificate setup (~$280–$350/yr + 1–2 weeks):**
   - Confirm legal business entity name, address, and Microsoft Entra ID tenant (Global Admin).
   - Purchase an EV Code Signing Certificate (Certum SimplySign cloud EV is lowest friction and ~$285–$299/yr; Sectigo/SSL.com resellers are comparable).
   - Complete Partner Center Hardware Developer Program registration + `SignableFile.bin` EV signing + business verification questionnaire.
3. **First signed package (Track A — Attestation):**
   - Build a clean Release x64 (and ARM64 if needed) package with `0.1.x.0` version bump, package into a `.cab` with an `amd64\` subfolder (no flat root files), sign the `.cab` with the EV cert, and submit for Attestation Signing in Partner Center.
   - Download Microsoft's signed `.sys` and `.cat`, verify signatures (`signtool verify /kp /v`), test install on a clean Windows 11 VM with **`testsigning off` and HVCI ON**, and test live on SKYTECH in normal mode with Fortnite.
4. **Later (Track B — WHQL / HLK, only if needed for public release or anti-cheat):**
   - Stand up a Windows HLK Controller VM (Windows Server) + Windows 11 x64 HLK Client VM.
   - Run `Device.Audio` (KS Topology, KS Position, power states), `SysFund` (Sleep/PnP reliability), `Device.DevFund.UniversalDriver.API`, and `Hypervisor Code Integrity Readiness`.
   - Submit the `.hlkx` package via Partner Center.

## 5. Zero-cost interim option for Fortnite right now

AudioWire already supports **VB-Audio Virtual Cable** as an alternative microphone bridge (`platform/windows/WinAudioBridge.cpp:80-92`). If you switch SKYTECH back to normal mode (`bcdedit /set testsigning off`, Secure Boot on) before completing Microsoft signing:

- **PC sound to iPhone** continues working immediately using regular Windows speakers (loopback capture needs no virtual driver).
- **iPhone microphone** can use either a regular PC microphone for Fortnite or an existing Microsoft-signed virtual audio cable (such as VB-Cable) until AudioWire's own driver is Microsoft-signed.
