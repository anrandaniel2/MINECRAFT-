# Render resolution

Open **Settings > Video > Render Resolution** to choose the world rendering size,
from 10% to 100% of each output dimension. For example, 50% renders a 1920 × 1080
world at 960 × 540 before upscaling it. The default is 100% on every device.
Your choice is saved for later sessions. Video presets preserve it; resetting
Video settings restores 100%.

On mobile platforms (Android and iOS), 100% is also an upper bound for adaptive
resolution: while the GPU takes longer than its share of the display interval, the
client lowers the world rendering size automatically (to at least 40%) and grows it
back once there is clear headroom. Adaptive frames reconstruct the world with one
bilinear sample so reconstruction never costs more than the world pixels it saves;
the HUD, menus and text stay at native resolution. Choosing a lower Render
Resolution fixes that size instead and keeps FSR1 EASU with the optional RCAS
sharpening. Set `CINNABAR_DYNAMIC_RESOLUTION=0` to disable adaptive scaling, or
`=1` to enable it on another platform; `CINNABAR_RENDER_SCALE` still pins one fixed
scale for diagnostics.

Upscaling uses FSR1 EASU. **FSR Sharpness** enables its RCAS sharpening pass;
Off skips RCAS. Bilinear filtering covers pending or failed FSR pipelines.
Upscaling pipelines compile only when scaling is enabled; none run at 100%.

Menus, HUD text, crosshairs and inventory previews render at the output's native
resolution. The hand and world-space nametags render with the world, including their
depth tests. Mouse input, picking and aim keep the output's original coordinates
and camera projection. Screenshots and recordings keep native output dimensions
and include the upscaled world and HUD. If native UI composition is unavailable,
the UI draws with the scaled world so Settings remains reachable.

Shader packs and Enhanced world effects receive the scaled view dimensions.
Scaling applies to a single full-window game camera, including HDR views. The
launcher, partial viewports and multiple cameras sharing one output retain their
native rendering size.
