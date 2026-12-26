# Virtual Input

Enable **Virtual Input** in **Window → Plugins**. In a Widget Blueprint Designer, open **Palette →
Virtual Input** (also available from **Add**). Click to place the default left stick, bottom-right
button, or right-side look region on a canvas, or drag to place your own bounds. **Full Rect** is
a layout command with zero margins, not an input target.

Bind the controls to named actions from **Project Input Map**. The defaults are MoveHorizontal,
MoveForward and Jump. Touch never synthesizes a keyboard key. A Touch Look Region takes a separate
finger and normally turns the possessed player's camera. **Blueprint Only** sends relative
movement to **Get Touch Look Delta** instead; it doesn't also rotate the built-in camera.

The button supports Circle, Rounded Rectangle, or Custom Image with separate Normal and Pressed
textures. If the pressed texture is empty, the normal art dims. Image and rectangle hit testing
uses the authored rectangle, even in transparent pixels. Circle uses a circular hit area.
Use **Show Buttons as → Pressed** in the Designer's context menu to compare art.

For an existing HUD, place controls in that widget and play. For a local editor smoke in a level
that has no HUD, save the widget and use **Add to Play HUD** once, then Play from the level.
The test mount is transient; it does not edit the level. In a packaged game use your normal
**Create Widget → Add to Viewport** setup. **Mobile Preview** frames the authored canvas without
editing its reference size; it is not a touch emulator or a measurement of hardware insets.

The plugin uses only the versioned public SDK. The host owns UI components, input capture,
rendering, serialization and action evaluation; controls become inert when the plugin unloads.
