// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

namespace AE::PoseDrive {

// Where a character is going to be, worked out from what the player asks for. It is the query a database's trajectory
// channels are compared with: a character that is asked to run forward should look for the poses that lead to running
// forward, not for the pose it is in. The model is the plainest one that answers for acceleration: the velocity closes
// on the wanted velocity by half of what is left every `halflife` seconds, and the facing turns toward the wanted
// facing the same way. Everything is planar and in the character's current frame: +Z is where it faces now, +X its
// side; a time before now is the straight line of the current velocity.

struct PlanarVector final {
    float x = 0.0F;
    float z = 0.0F;
};

struct TrajectoryInput final {
    /// Metres per second, now.
    PlanarVector currentVelocity;
    /// Metres per second the player asks for.
    PlanarVector desiredVelocity;
    /// Which way the player wants the character to face (any length); a zero vector means "toward the desired
    /// velocity", and when that is zero too, the character keeps facing the way it does.
    PlanarVector desiredFacing;
    /// Seconds for the velocity (and the facing) to cover half the way to what is wanted. Zero: at once.
    float halflifeSeconds = 0.3F;
};

struct TrajectoryPoint final {
    /// Where the root is, metres, in the current frame.
    PlanarVector position;
    /// Which way it faces: a unit vector in the current frame.
    PlanarVector facing{0.0F, 1.0F};
    /// Derivative of position in the same frame, in metres per second.
    PlanarVector velocity;
};

// Following a path: the player (or the game's AI) gives a place to go, and the velocity the character should have is
// worked out from where it is. World space is planar too (x, z); the heading is the yaw of the character's facing in
// radians, 0 along +Z and positive toward +X.

struct PathInput final {
    PlanarVector position;
    PlanarVector target;
    /// Yaw of the character's facing, radians.
    float headingRadians = 0.0F;
    /// Metres per second while far from the target.
    float speed = 1.5F;
    /// Metres from the target inside which the speed falls off in proportion to the distance, so the character
    /// arrives instead of overshooting. Zero: full speed up to the target.
    float arrivalRadius = 0.5F;
    /// Metres from the target at which it counts as reached (zero velocity).
    float stopRadius = 0.05F;
};

/// A world vector in the character's frame (+Z where it faces, +X to its side).
[[nodiscard]] PlanarVector ToCharacterFrame(const PlanarVector& world, float headingRadians) noexcept;

/// The velocity, in the character's frame, that takes it to the target. Zero when there, or for non-finite input.
[[nodiscard]] PlanarVector PathVelocity(const PathInput& input) noexcept;

/// The trajectory `seconds` from now (negative: before now). Non-finite input gives the point of a character standing
/// still.
[[nodiscard]] TrajectoryPoint PredictTrajectory(const TrajectoryInput& input, float seconds) noexcept;

} // namespace AE::PoseDrive
