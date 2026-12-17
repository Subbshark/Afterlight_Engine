# Input Lab

Enable **Input Lab** in **Window → Plugins** and restart the editor if prompted.
Open **Tools → Input Lab**, check **Capture Play**, then start Play in the Game workspace.
The tool opens as a Level tab below the viewport. Its controls change only this view.
Use **Recent only** for the last 64 changes, newest first. **Clear** drops this history.
The close button removes the tab. Hiding the tab or closing it disarms capture.
Stopping or pausing after live capture also disarms it. Capture is off on every open.

## What the readings mean

- On desktop, **Key** shows held stock gameplay keys and keys bound to registered actions.
  The reader uses engine frame snapshots. Very short presses between snapshots can be missed.
  **Mapped** uses the engine's registered button and axis queries after contexts, priorities and
  consumption. No action is inferred from a key. Gameplay scripts and the stock player's
  movement, jump and interaction fallbacks can still act on raw controls.
- **Pad** shows the engine's pre-deadzone axis sample and the committed filtered value.
  Triggers have already been converted by the backend to 0–1. The deadzone comes from
  the device input system. A named action trigger threshold and the editor's virtual
  stick are separate. Neutral axes are omitted. No gamepad connection is simulated.
- On the Android editor, **Touch** uses surface contact IDs and physical pixels relative
  to the Level image. A claimed contact belongs to the editor's viewport controller.
  The optional **Markers** are drawn over the displayed image, clipped to its edges.
  A contact must begin inside the image. Leaving it cancels inspection of that ID.
  The last known position is used on release. Up to 16 contacts and 32 transitions
  between reads are retained. No synthetic mouse or standalone Android runtime touch
  is counted. This editor backend does not attach Play keyboard or gamepad adapters,
  so it reports these and mapped actions as unavailable. Desktop has no touch feed.

Only an opted-in, visible Play panel can read the service. Text entry, loading, other
windows, blocking menus and loss of focus suspend sampling. On desktop, release held keys
after returning to the Play viewport. No text, file export, device identifiers, input
injection, action edits or remapping are part of this tool. Use Input Map for bindings.

## Verification

Run `python3 Engine/Plugins/Editor/InputLab/Tests/run_smoke.py` with a C++23 compiler.
It runs a native plugin entry fixture and real input systems with injected test states.
The `PluginLevelPanel` engine test exercises ownership, visibility and unload.
For a desktop check, use Tools → Input Lab, start capture and Play, hold W or Space,
release it, and inspect the raw and mapped rows. Check a text field and another window,
then hide and reopen the tab. For device verification use the Android editor, check
Markers, touch with two fingers, lift one, cancel the other and switch focus. Check
ring alignment after resizing the dock and verify the original gestures still work.
