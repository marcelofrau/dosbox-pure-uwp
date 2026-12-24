# Xbox Mouse Support — The Identity Allowlist Problem

**Read this before implementing `MouseDevice` / raw mouse input on Xbox.**
It explains why the desktop mouse fix in `02-architecture.md` is necessary but
**not sufficient** for physical USB mouse input on a retail Xbox in Dev Mode,
and how the only known workaround (package identity spoof) works, what it
breaks, and how to test it safely.

Related docs:

- `01-investigation.md` — current mouse code map in this repo.
- `02-architecture.md` — dual pipeline (absolute position + raw delta).
- `03-plan.md` — phased execution plan (desktop fix first).
- XBVault design for package identity changes / migration:
  `C:\Users\marcelo\workspace\xb-homebrew-vault\docs\feature-package-identity-migration.md`
- Reference implementation: `xanstomper/Tiramisu`, `XBOX-MOUSE.md`
  (https://github.com/xanstomper/Tiramisu/blob/master/XBOX-MOUSE.md)

---

## 1. TL;DR

- **Xbox does not deliver physical USB mouse input to ordinary third-party UWP
  apps.** This is a platform allowlist, not a bug in our code.
- `CoreWindow::PointerMoved/Pressed/Released` for a physical mouse and
  `Windows::Devices::Input::MouseDevice::GetForCurrentView()->MouseMoved` are
  expected to be dead/refused under the default package identity.
- `GameInput` mouse subscription was observed returning
  `0x80004001` (`E_NOTIMPL`) on Xbox Series S for a normal-identity sideloaded
  package (Tiramisu `XBOX-MOUSE.md`).
- The only known workaround is the **Microsoft Edge identity spoof**: build the
  package with `Identity Name="Microsoft.MicrosoftEdge"` (or a suffixed
  variant), Microsoft's publisher DN, signed by a self-signed cert with that
  exact subject. On a tested Series S, the spoofed package received physical
  mouse motion.
- The allowlist premise is **unverified by Microsoft documentation** — treat it
  as an experiment to confirm on the console, not a guaranteed contract.
- Adding `MouseDevice` in `App.cpp` is still worth doing **first** because it
  fixes the real desktop bug (mouselook stops at screen edge) and is a
  prerequisite for whatever input source works on Xbox.

---

## 2. Platform facts

### 2.1 UWP "mouse mode" is not hardware mouse

Xbox UWP apps get a virtual pointer driven by the controller by default ("mouse
mode"), delivered through normal `CoreWindow` pointer events. That is **not** a
physical USB mouse and does not feed `MouseDevice` raw deltas. Do not confuse
controller-driven pointer movement (and our own `m_gamepadMouseMode` in
`dosbox_uwpMain.cpp:588-706`) with hardware mouse support.

### 2.2 Microsoft's stated policy

Microsoft support and Q&A answers state that mouse/keyboard support on Xbox is
enabled per title by the publisher; UWP developers cannot enable hardware mouse
themselves, and it is not broadly available for UWP apps. Enabling is a
publisher opt-in held outside the package (Store / title configuration), with
no supported switch for sideloaded Dev Mode packages.

### 2.3 Observed behavior (Tiramisu, Xbox Series S, Dev Mode)

| Package identity | Result |
|------------------|--------|
| Normal sideloaded identity (`Xan.Tiramisu`) | No physical mouse. GameInput mouse callback fails `hr=0x80004001` (`E_NOTIMPL`) |
| Edge-spoofed identity | `keyboard=1 mouse=1`, `PointerDevices count=1`, `physical relative mouse motion received` |

Tiramisu's host consumes pointer input from three possible sources on the
spoofed build:

1. `CoreWindow::PointerPressed` / `PointerMoved` / `PointerReleased`
   (`PointerUpdateKind` → button bits).
2. `GameInputKindMouse` (relative deltas + buttons; GDK/native path).
3. `Windows::Devices::Input::MouseDevice` / `MouseCapabilities`.

For our UWP frontend, `CoreWindow` pointer events + `MouseDevice::MouseMoved`
are the practical UWP APIs (GameInput via `native_gameinput.h` is a GDK-side
path Tiramisu uses in its in-process Win32 runtime; do not assume it is
available in plain C++/CX UWP without checking the installed SDK/licensing).

---

## 3. How the Edge identity spoof works

### 3.1 Package identity math

```text
Package Family Name (PFN) = <Identity Name>_<PublisherId>
PublisherId = 13-char hash derived from the manifest Publisher string
Publisher string = "CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, S=Washington, C=US"
  -> PublisherId = 8wekyb3d8bbwe
```

- `Identity Name` is free text.
- `Publisher` must match the signing certificate subject **exactly**.
- You can mint a self-signed cert with any subject; Dev Mode sideload only
  requires the cert to be trusted on the target console.

### 3.2 Current DOSBox Pure UWP identity

`dosbox-uwp/Package.appxmanifest:10-13`:

```xml
<Identity
  Name="81ef2129-2f08-4d22-9816-050b2b62b308"
  Publisher="CN=Marcelo Frau"
  Version="1.0.0.241" />
```

Current PFN is `81ef2129-2f08-4d22-9816-050b2b62b308_<hash of CN=Marcelo Frau>`.
Changing the identity changes the PFN, which:
- makes Windows treat the build as a **different app** (no in-place update),
- moves `LocalState` to a new folder (lost unless migrated),
- breaks XBVault's matching of the installed package to its catalog entry unless
  an identity alias is configured (see XBVault doc).

### 3.3 Candidate spoof identities

| Candidate `Identity Name` | Resulting PFN | Notes |
|---------------------------|---------------|-------|
| `Microsoft.MicrosoftEdge` | `Microsoft.MicrosoftEdge_8wekyb3d8bbwe` | Exact known-working PFN from Tiramisu; conflicts with real Edge if registered and with any other spoofed app using the exact same identity |
| `Microsoft.MicrosoftEdge.DOSBoxPure` | `Microsoft.MicrosoftEdge.DOSBoxPure_8wekyb3d8bbwe` | Preferred if the allowlist matches only Name prefix / publisher hash; distinct PFN, separate `LocalState`, can coexist with ScummVM |
| `Microsoft.MicrosoftEdge.<anything>` | `..._8wekyb3d8bbwe` | Test first on the console — unknown whether the shell matches exact PFN or a prefix |

**Decision order:** test a suffixed name on the console first. Only fall back to
the exact `Microsoft.MicrosoftEdge` identity if the suffixed name fails to
receive physical mouse input.

### 3.4 Collision constraints

Two packages cannot share one identity on the same console:

- Same `Name` + same `PublisherId` = same package family. Installing a second
  package with the same PFN acts as an in-place update (higher version) or fails
  with `0x80073CF3` ("a different package with the same name is already
  installed").
- Both packages would share `LocalAppData\Packages\<PFN>\LocalState` — configs
  and saves overwrite each other.
- The ScummVM UWP port is considering the same mouse spoof. Coordinate naming:
  if suffixing works, use `Microsoft.MicrosoftEdge.DOSBoxPure` here and
  `Microsoft.MicrosoftEdge.ScummVM` there. If only the exact Edge PFN works,
  ScummVM and DOSBox cannot be installed at the same time — only one can own
  that identity.

### 3.5 Signing / cert constraints

Reference recipe (Tiramisu `tools/edge_spoof.py`, `tools/edge-spoof.sh`,
`XBOX-MOUSE.md`):

1. Manifest `Identity Name` = chosen spoof name.
2. Manifest `Identity Publisher` = exact Microsoft DN string above.
3. Self-signed cert whose subject is exactly that same string.
4. Sign the MSIX with that cert; keep the **normal** dev cert untouched.

Local build/pack pitfalls in this repo:

- `scripts/package.ps1:10-24` creates `certs\dosbox-uwp.pfx` with subject
  `CN=Marcelo Frau` if missing and signs with it. Do **not** overwrite or reuse
  that cert for the spoofed flavor. Add a second flavor/cert (for example
  `certs\edge-dev.pfx` + `certs\edge-dev.cer`) and a separate output directory,
  mirroring Tiramisu's normal vs `Tiramisu-EdgeSpoof.msix` split.
- `scripts/install.ps1:42-49` trusts a hardcoded cert thumbprint
  (`F968DA788741D89E236A777BA5E7B8BDBC7429CB`). Each flavor needs its own
  thumbprint/cer install path.
- `PackageCertificateThumbprint` in the `.vcxproj` / packaging config must match
  the cert used to sign that flavor.
- Cert subject must round-trip **exactly** as the manifest `Publisher` string,
  field order included, or SignTool fails with `0x8007000B`. OpenSSL drops
  `S=` and MSIX tools read RDNs back in reverse order — Tiramisu builds the
  cert subject with RDNs in reverse
  (`/C=US/ST=Washington/L=Redmond/O=Microsoft Corporation/CN=Microsoft Corporation`)
  and verifies by unpacking the produced MSIX. Verify the signed package's
  manifest Publisher after packing.
- `mp:PhoneIdentity` in the DOSBox manifest (`PhoneProductId` GUID) is unrelated
  to the PFN; if the manifest validator complains, update it alongside or leave
  it as-is — verify with `MakeAppx` round-trip.

### 3.6 Deploy/test gotchas

- Trust the spoof cert on the console first (root/trusted people) or install via
  the same mechanism used by `scripts/install.ps1`.
- `Package.appxmanifest` `Identity Name` and `Publisher` must match the signed
  cert; any mismatch fails at build/sign (`0x8007000B`).
- If install fails `0x80073CF3`, a package with that PFN is already registered
  (possibly a real Edge or the other emulator's spoof build). Check the installed
  package list before retrying.
- To switch back, uninstall the spoofed package; keep `LocalState` backed up
  first if you care about its contents.
- Own Dev Mode console only. Do not submit this identity to the Store. Future
  console OS builds may reject the signature or enforce the allowlist
  server-side.

---

## 4. What this means for the DOSBox mouse implementation

### 4.1 Existing pipeline (see `01-investigation.md` for full map)

```text
CoreWindow PointerMoved/Pressed/Released/WheelChanged  (App.cpp)
  -> dosbox_uwpMain::OnPointerMove/Down/Up/Wheel
  -> RetroCore::SetMouseMove / SetPointer / SetMouseButton / SetMouseWheel
  -> retro_input_state RETRO_DEVICE_MOUSE + DBPS_GetMouse (PUREMENU cursor)
```

`MOUSE_SUPPORT` is defined unconditionally in `dosbox-uwp.vcxproj`; there is no
Xbox-specific code path disabling the pipeline. The failure on Xbox is **above**
the app: the shell does not deliver physical mouse events to a normal-identity
UWP app.

### 4.2 Step 1 — Desktop fix (`MouseDevice` raw delta) — do this regardless

Implement `02-architecture.md` / `03-plan.md` Phase 1 + 1.5 first:

- Subscribe `MouseDevice::GetForCurrentView()->MouseMoved` in `App::SetWindow()`
  (guard for `nullptr` / exceptions — on Xbox normal identity it may return
  null or never fire).
- Add `App::OnRawMouseMoved` → `dosbox_uwpMain::OnRawMouseDelta(dx, dy)` →
  `RetroCore::SetMouseMove`.
- Make `MouseDevice` the sole caller of `SetMouseMove` for physical mouse;
  stop deriving `relX/relY` from `CoreWindow` absolute position diffs in
  `OnPointerMove` (this is the desktop "cursor clamps at screen edge" bug).
- Keep `CoreWindow` absolute position for `SetPointer` (PUREMENU visual cursor)
  and for buttons/wheel as the existing path.
- Keep `m_gamepadMouseMode` (controller stick → `SetMouseMove`) working; update
  the `m_lastPointerTime` idle-suppression heuristic to also count raw mouse
  delta activity so a physical mouse suppresses the virtual cursor.
- Validate on Windows desktop with a mouselook DOS game; confirm mouselook
  keeps turning at screen edges and PUREMENU cursor/buttons still work.

This fixes desktop and gives a clean raw-delta feed for any source. It does
**not** by itself make a physical mouse work on Xbox under the normal identity.

### 4.3 Step 2 — Xbox input plumbing under the spoofed identity

On a spoofed build, the shell is expected to deliver physical mouse events.
Consume every source without double-counting:

1. **`CoreWindow::PointerMoved/Pressed/Released/WheelChanged`** — already wired.
   Verify with logging whether absolute position updates arrived from the
   physical mouse. Buttons and wheel stay here (unless logging proves they do
   not fire; then poll `PointerPoint::GetCurrentPoint` or check `MouseDevice`
   alternatives).
2. **`MouseDevice::MouseMoved`** — raw deltas to `OnRawMouseDelta` →
   `SetMouseMove`. If `MouseDevice` is unavailable/refused on Xbox even with the
   spoof, fall back to `CoreWindow` position-diff deltas (the old method, clamped
   at edges) until a better source is proven.
3. **`PointerEntered/PointerExited`** — optional log-only diagnostics, as in
   `03-plan.md` Phase 0.

Conflict rules (from `02-architecture.md`):

- Never feed both `CoreWindow` diff deltas and `MouseDevice` deltas into
  `SetMouseMove` for the same motion — double movement.
- `MouseDevice` is motion-only; buttons/wheel remain on `CoreWindow` events.
- If `PointerMoved` absolute position is frozen/quantized on Xbox, accumulate a
  virtual cursor `(x, y)` from raw deltas clamped to 0..1 and feed `SetPointer`
  (Phase 3 fallback in `03-plan.md`).
- `App.cpp:91` sets `window->PointerCursor = nullptr`; the app draws its own
  cursor. On spoofed Xbox builds confirm whether the shell cursor appears and
  avoid double cursors.

### 4.4 Logging to prove which gate is open

Use `spdlog::info` (per `AGENTS.md` logging rule). Add rate-limited logs:

- At startup: `MouseCapabilities().MousePresent`, `MouseDevice::GetForCurrentView()`
  result (null or ok), package PFN (`Windows.ApplicationModel.Package::Current->Id->FamilyName`)
  so logs show which identity build is running.
- On `OnPointerMoved` (throttled): first time + every N events, with position.
- On `OnPointerPressed/Released/WheelChanged`: button/kind/delta.
- On `OnRawMouseMoved`: first event + throttled deltas.
- Log every pointer source that actually fires; absence of logs under normal
  identity vs presence under spoof is the proof the allowlist gate is the cause.

Expected baseline on normal identity: no `OnPointerMoved`/`OnRawMouseMoved` from
a physical mouse; if GameInput/MouseDevice is attempted, expect
`0x80004001`-class failure or no callback. Under spoof: physical mouse produces
pointer events/deltas and the logs show them.

---

## 5. Test protocol (empirical, in order)

1. **Desktop (VS2022 Debug)** — implement Phase 1 + 1.5; Blood mouselook keeps
   turning at screen edges; buttons/wheel/PUREMENU cursor still work.
2. **Console, normal identity** — deploy current identity, connect xb-xray
   (`nc <ip> 9000`), check logs: `MousePresent`, no physical pointer events
   (baseline for the allowlist).
3. **Console, spoofed build (suffixed name first)** — build flavor with
   `Identity Name="Microsoft.MicrosoftEdge.DOSBoxPure"` + Microsoft Publisher +
   matching self-signed cert; trust cert; deploy; launch. With a USB mouse:
   - move: logs show `PointerMoved` and/or `MouseMoved`; DOS cursor/mouselook moves;
   - left/right/middle click: `PointerPressed/Released` logs + DOS button events;
   - wheel: `PointerWheelChanged` logs + DOS wheel;
   - PUREMENU cursor tracks and gamepad-sim mouse mode still works/doesn't fight;
   - verify PFN in Device Portal / log.
4. **If suffixed name fails**: build exact `Microsoft.MicrosoftEdge` flavor and
   repeat. Only one app can hold that identity at a time — remember ScummVM.
5. **LocalState migration check** — confirm old identity's config/saves are
   preserved (back up via Device Portal `LocalAppData` before uninstalling old
   package; restore into new package's `LocalAppData\<new FullName>\LocalState`).
6. **Fallback if spoof fails entirely** — accept no hardware mouse on Xbox;
   keep controller-driven cursor/gamepad-mouse mode (`m_gamepadMouseMode`) and
   the PUREMENU visual cursor; document the limitation instead of stacking
   unverified API workarounds.

---

## 6. Relationship with XBVault / catalog

- XBVault matches installed packages to catalog entries by Name, DisplayName and
  PFN heuristics (`VersionCheckerService`). Changing `Identity Name` to a spoof
  name means the installed package no longer matches by name; the catalog needs
  an identity alias and XBVault needs the migration-update flow described in
  `C:\Users\marcelo\workspace\xb-homebrew-vault\docs\feature-package-identity-migration.md`.
- Keep the catalog `id` stable across identity changes; add alias entries for
  old and new names/PFNs; never assign the same exact spoof PFN to two catalog
  apps (ScummVM + DOSBox collision).
- The DOSBox package currently uses a GUID `Name` in the manifest; before
  switching to a spoof identity, note that the old PFN's `LocalState` must be
  carried over to the new PFN.

---

## 7. Packaging script and generated artifacts (2026-12-20)

- `scripts/package-edge-spoof.ps1` repacks any built MSIX under a spoof
  Identity Name + Publisher, signs with a cached self-signed cert in `certs/`,
  and verifies by unpacking the produced MSIX.
- Test build generated: `dist/edge-spoof/dosbox-pure-uwp-edge-spoof.msix`
  (Name `Microsoft.MicrosoftEdge.DOSBoxPure`, Version 1.0.0.244, cert
  `dist/edge-spoof/dosbox-pure-uwp-edge-spoof.cer`).
- Same Publisher string as Microsoft => PFN suffix `8wekyb3d8bbwe`; suffixed
  Name avoids colliding with real Edge and with ScummVM's spoof package.
- Repacking does not add mouse code; source still lacks the `MouseDevice` raw
  path (grep found none as of this date). Script is for the identity test once
  the code exists in a build.
- Not tested on Xbox hardware yet.

## 8. Risk checklist

- [ ] Allowlist premise (PFN identity spoof enables physical mouse) verified on
      this console with logged pointer events — not assumed.
- [ ] Suffixed identity tested before falling back to exact Edge PFN.
- [ ] Normal build/identity and cert untouched; spoof build has its own flavor,
      cert, and output dir.
- [ ] Cert subject matches manifest Publisher exactly (round-trip verified).
- [ ] No collision with real Edge or ScummVM spoof (PFN checked in install list).
- [ ] Old `LocalState` backed up before uninstalling old identity.
- [ ] Never used for Store submission; own Dev Mode console only.
