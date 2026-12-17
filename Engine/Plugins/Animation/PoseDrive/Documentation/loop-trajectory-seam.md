# Root-motion loop trajectories

Rebuild Pose Databases to regenerate indexed rows with this fix. In a loop
with matching start/end ground heading, trajectory and position-based velocity
features carry the authored translation across the wrap, including past offsets.
In-place loops do not gain travel. A clip with a different ending heading still
uses its authored wrap; a translation alone cannot extrapolate that turn.
This changes search features only, not clip timing, movement, graph inputs,
or which clip assets can be played.

The builder also ignores standard deviation below 1e-5 when normalizing an otherwise
constant channel so finite-difference noise does not become a strong feature.
