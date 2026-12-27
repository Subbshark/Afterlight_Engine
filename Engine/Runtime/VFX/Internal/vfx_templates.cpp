// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_templates.h"
#include "vfx_flipbook.h"

#include <utility>
#include <string>
#include <string_view>
#include <vector>

namespace AE::VFX {
namespace {

using Asset::ParticleColorInput;
using Asset::ParticleEmitterAsset;
using Asset::ParticleFloatInput;
using Asset::ParticleGradientStop;
using Asset::ParticleModuleType;
using Asset::ParticleModule;
using Asset::ParticleSystemAsset;
using Asset::ParticleValueKind;
using Asset::ParticleVectorInput;

[[nodiscard]] ParticleFloatInput ConstFloat(const float value) noexcept {
    ParticleFloatInput input;
    input.kind = ParticleValueKind::Constant;
    input.constant = value;
    return input;
}

[[nodiscard]] ParticleFloatInput RandomFloat(const float minVal, const float maxVal) noexcept {
    ParticleFloatInput input;
    input.kind = ParticleValueKind::RandomRange;
    input.min = minVal;
    input.max = maxVal;
    return input;
}

[[nodiscard]] ParticleFloatInput CurveFloat(std::initializer_list<std::pair<float, float>> points,
                                                  const bool smooth = true) {
    ParticleFloatInput input;
    input.kind = ParticleValueKind::Curve;
    input.scale = 1.0F;
    input.curve.smooth = smooth;
    input.curve.keys.reserve(points.size());
    for (const auto& [t, v] : points) {
        input.curve.keys.push_back(Asset::ParticleCurveKey{t, v, 0.0F, 0.0F});
    }
    return input;
}

[[nodiscard]] ParticleVectorInput ConstVec(const Math::Vector3& v) noexcept {
    ParticleVectorInput input;
    input.kind = ParticleValueKind::Constant;
    input.constant = v;
    return input;
}

[[nodiscard]] ParticleColorInput ConstColor(const Math::Color& c, const float alpha = 1.0F) noexcept {
    ParticleColorInput input;
    input.kind = ParticleValueKind::Constant;
    input.constant = c;
    input.alpha = alpha;
    return input;
}

[[nodiscard]] ParticleColorInput GradientColor(
    std::initializer_list<ParticleGradientStop> stops) {
    ParticleColorInput input;
    input.kind = ParticleValueKind::Gradient;
    input.gradient.stops.assign(stops.begin(), stops.end());
    return input;
}

[[nodiscard]] ParticleSystemAsset BuildEmptyTemplate() {
    ParticleSystemAsset system;
    system.duration = 2.0F;
    system.looping = true;
    system.warmUpSeconds = 0.0F;
    system.fixedBounds = {{-2.0F, -2.0F, -2.0F}, {2.0F, 2.0F, 2.0F}};

    ParticleEmitterAsset emitter;
    emitter.name = "Emitter";
    emitter.maxParticles = 1000U;

    std::uint32_t nextId = 1U;
    ParticleModule rate = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnRate);
    emitter.emitterUpdate.push_back(std::move(rate));

    emitter.particleSpawn.push_back(
        Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ShapePoint));
    ParticleModule life =
        Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialLifetime);
    emitter.particleSpawn.push_back(std::move(life));

    emitter.render.push_back(
        Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpriteRenderer));

    system.emitters.push_back(std::move(emitter));
    return system;
}

[[nodiscard]] ParticleSystemAsset BuildFountainTemplate() {
    ParticleSystemAsset system;
    system.duration = 4.0F;
    system.looping = true;
    system.warmUpSeconds = 0.0F;
    system.fixedBounds = {{-4.0F, -1.0F, -4.0F}, {4.0F, 7.0F, 4.0F}};

    ParticleEmitterAsset emitter;
    emitter.name = "WaterJets";
    emitter.maxParticles = 2000U;

    std::uint32_t nextId = 1U;
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnRate);
        mod.floats["Rate"] = ConstFloat(120.0F);
        emitter.emitterUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ShapeSphere);
        mod.floats["Radius"] = ConstFloat(0.08F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::VelocityInCone);
        mod.floats["Angle"] = ConstFloat(12.0F);
        mod.floats["Speed"] = RandomFloat(6.0F, 8.5F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialLifetime);
        mod.floats["Lifetime"] = RandomFloat(1.4F, 1.9F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSize);
        mod.floats["Size"] = RandomFloat(0.06F, 0.12F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialColor);
        mod.colors["Color"] = ConstColor({0.75F, 0.92F, 1.0F}, 0.85F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Gravity);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Drag);
        mod.floats["Coefficient"] = ConstFloat(0.15F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ColorOverLife);
        mod.colors["Color"] = GradientColor({
            {0.0F, {1.0F, 1.0F, 1.0F}, 1.0F},
            {0.7F, {0.8F, 0.95F, 1.0F}, 0.7F},
            {1.0F, {0.9F, 0.98F, 1.0F}, 0.0F},
        });
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SizeOverLife);
        mod.floats["Scale"] = CurveFloat({{0.0F, 0.8F}, {0.5F, 1.0F}, {1.0F, 0.4F}});
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CollisionPhysics);
        mod.floats["Bounce"] = ConstFloat(0.55F);
        mod.floats["Friction"] = ConstFloat(0.18F);
        mod.floats["LifeLoss"] = ConstFloat(0.05F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpriteRenderer);
        mod.ints["Facing"] = 1;
        mod.ints["Blend"] = 1;
        mod.floats["SoftDistance"] = ConstFloat(0.15F);
        emitter.render.push_back(std::move(mod));
    }

    system.emitters.push_back(std::move(emitter));
    return system;
}

[[nodiscard]] ParticleSystemAsset BuildSparksTemplate() {
    ParticleSystemAsset system;
    system.duration = 2.0F;
    system.looping = true;
    system.warmUpSeconds = 0.0F;
    system.fixedBounds = {{-5.0F, -2.0F, -5.0F}, {5.0F, 5.0F, 5.0F}};

    ParticleEmitterAsset emitter;
    emitter.name = "Sparks";
    emitter.maxParticles = 2000U;

    std::uint32_t nextId = 1U;
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnRate);
        mod.floats["Rate"] = ConstFloat(180.0F);
        emitter.emitterUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnBurst);
        mod.ints["Count"] = 40;
        emitter.emitterUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ShapeSphere);
        mod.floats["Radius"] = ConstFloat(0.1F);
        mod.ints["Surface"] = 1;
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::VelocityInCone);
        mod.floats["Angle"] = ConstFloat(55.0F);
        mod.floats["Speed"] = RandomFloat(4.0F, 9.0F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialLifetime);
        mod.floats["Lifetime"] = RandomFloat(0.4F, 0.95F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSize);
        mod.floats["Size"] = RandomFloat(0.04F, 0.08F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialColor);
        mod.colors["Color"] = ConstColor({1.0F, 0.65F, 0.25F}, 1.0F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Gravity);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Drag);
        mod.floats["Coefficient"] = ConstFloat(0.8F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ColorOverLife);
        mod.colors["Color"] = GradientColor({
            {0.0F, {1.0F, 0.95F, 0.65F}, 1.0F},
            {0.5F, {1.0F, 0.45F, 0.1F}, 0.9F},
            {1.0F, {0.8F, 0.15F, 0.02F}, 0.0F},
        });
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SizeOverLife);
        mod.floats["Scale"] = CurveFloat({{0.0F, 1.0F}, {1.0F, 0.1F}});
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CollisionPhysics);
        mod.floats["Bounce"] = ConstFloat(0.65F);
        mod.floats["Friction"] = ConstFloat(0.12F);
        mod.floats["LifeLoss"] = ConstFloat(0.08F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpriteRenderer);
        mod.ints["Facing"] = 2;
        mod.floats["StretchScale"] = ConstFloat(0.035F);
        mod.floats["Emissive"] = ConstFloat(3.0F);
        emitter.render.push_back(std::move(mod));
    }

    system.emitters.push_back(std::move(emitter));
    return system;
}

[[nodiscard]] ParticleSystemAsset BuildFireTemplate() {
    ParticleSystemAsset system;
    system.duration = 3.0F;
    system.looping = true;
    system.warmUpSeconds = 0.0F;
    system.fixedBounds = {{-4.0F, -0.5F, -4.0F}, {4.0F, 6.0F, 4.0F}};
    system.scalability[0] = {0.45F, 120U, 45.0F};
    system.scalability[1] = {0.75F, 300U, 75.0F};

    // Emitter 1: Flames
    {
        ParticleEmitterAsset flames;
        flames.name = "Flames";
        flames.maxParticles = 800U;
        std::uint32_t nextId = 1U;

        ParticleModule rate = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnRate);
        rate.floats["Rate"] = ConstFloat(48.0F);
        flames.emitterUpdate.push_back(std::move(rate));

        ParticleModule shape =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ShapeCylinder);
        shape.floats["Radius"] = ConstFloat(0.25F);
        shape.floats["Height"] = ConstFloat(0.15F);
        flames.particleSpawn.push_back(std::move(shape));

        ParticleModule vel =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::VelocityInCone);
        vel.floats["Angle"] = ConstFloat(14.0F);
        vel.floats["Speed"] = RandomFloat(1.2F, 2.4F);
        flames.particleSpawn.push_back(std::move(vel));
        ParticleModule inherit = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InheritOwnerVelocity);
        inherit.floats["Scale"] = ConstFloat(0.65F);
        flames.particleSpawn.push_back(std::move(inherit));

        ParticleModule life =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialLifetime);
        life.floats["Lifetime"] = RandomFloat(0.55F, 0.95F);
        flames.particleSpawn.push_back(std::move(life));

        ParticleModule size = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSize);
        size.floats["Size"] = RandomFloat(0.58F, 0.92F);
        flames.particleSpawn.push_back(std::move(size));

        ParticleModule rot =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialRotation);
        rot.floats["Rotation"] = RandomFloat(-12.0F, 12.0F);
        flames.particleSpawn.push_back(std::move(rot));

        ParticleModule spin = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSpin);
        spin.floats["Spin"] = RandomFloat(-18.0F, 18.0F);
        flames.particleSpawn.push_back(std::move(spin));

        ParticleModule buoyancy = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Gravity);
        buoyancy.vectors["Acceleration"] = ConstVec({0.0F, 1.5F, 0.0F});
        flames.particleUpdate.push_back(std::move(buoyancy));

        ParticleModule drag = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Drag);
        drag.floats["Coefficient"] = ConstFloat(0.6F);
        flames.particleUpdate.push_back(std::move(drag));
        ParticleModule curl = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CurlNoise);
        curl.floats["Strength"] = ConstFloat(1.6F);
        curl.floats["Frequency"] = ConstFloat(2.0F);
        curl.floats["Speed"] = ConstFloat(1.3F);
        flames.particleUpdate.push_back(std::move(curl));
        ParticleModule wake = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ObjectWake);
        wake.floats["Radius"] = ConstFloat(1.2F);
        wake.floats["Strength"] = ConstFloat(3.0F);
        flames.particleUpdate.push_back(std::move(wake));
        ParticleModule collision = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CollisionPhysics);
        collision.floats["Bounce"] = ConstFloat(0.0F);
        collision.floats["Friction"] = ConstFloat(0.12F);
        collision.floats["RadiusScale"] = ConstFloat(0.45F);
        flames.particleUpdate.push_back(std::move(collision));

        ParticleModule col =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ColorOverLife);
        col.colors["Color"] = GradientColor({
            {0.0F, {1.0F, 1.0F, 1.0F}, 0.0F},
            {0.14F, {1.0F, 0.96F, 0.85F}, 0.66F},
            {0.65F, {1.0F, 0.78F, 0.5F}, 0.4F},
            {1.0F, {0.85F, 0.5F, 0.22F}, 0.0F},
        });
        flames.particleUpdate.push_back(std::move(col));

        ParticleModule sizeCurve =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SizeOverLife);
        sizeCurve.floats["Scale"] = CurveFloat({{0.0F, 0.6F}, {0.35F, 1.15F}, {1.0F, 0.2F}});
        flames.particleUpdate.push_back(std::move(sizeCurve));

        ParticleModule renderer =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpriteRenderer);
        renderer.ints["Facing"] = 1;
        renderer.ints["Blend"] = 0;
        renderer.strings["Texture"] = std::string(kFireFlipbookPath);
        renderer.ints["Rows"] = renderer.ints["Columns"] = kBuiltinFlipbookGrid;
        renderer.ints["FrameBlend"] = 1;
        renderer.floats["Emissive"] = ConstFloat(0.95F);
        renderer.floats["SoftDistance"] = ConstFloat(0.3F);
        flames.render.push_back(std::move(renderer));

        // The same live flame particles carry the rising transparent shimmer.
        auto heat=Asset::MakeDefaultParticleModule(nextId++,ParticleModuleType::HeatDistortionRenderer);
        heat.floats["Radius"]=ConstFloat(0.45F);
        heat.floats["Intensity"]=ConstFloat(3.5F);
        flames.render.push_back(std::move(heat));
        system.emitters.push_back(std::move(flames));
    }

    // Emitter 2: Rising Embers
    {
        ParticleEmitterAsset embers;
        embers.name = "Embers";
        embers.maxParticles = 400U;
        std::uint32_t nextId = 1U;

        ParticleModule rate = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnRate);
        rate.floats["Rate"] = ConstFloat(30.0F);
        embers.emitterUpdate.push_back(std::move(rate));

        ParticleModule shape = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ShapeSphere);
        shape.floats["Radius"] = ConstFloat(0.25F);
        embers.particleSpawn.push_back(std::move(shape));

        ParticleModule vel =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::VelocityInCone);
        vel.floats["Angle"] = ConstFloat(30.0F);
        vel.floats["Speed"] = RandomFloat(1.8F, 3.6F);
        embers.particleSpawn.push_back(std::move(vel));
        ParticleModule inherit = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InheritOwnerVelocity);
        inherit.floats["Scale"] = ConstFloat(0.9F);
        embers.particleSpawn.push_back(std::move(inherit));

        ParticleModule life =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialLifetime);
        life.floats["Lifetime"] = RandomFloat(0.9F, 1.8F);
        embers.particleSpawn.push_back(std::move(life));

        ParticleModule size = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSize);
        size.floats["Size"] = RandomFloat(0.03F, 0.06F);
        embers.particleSpawn.push_back(std::move(size));

        ParticleModule buoyancy = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Gravity);
        buoyancy.vectors["Acceleration"] = ConstVec({0.0F, 0.6F, 0.0F});
        embers.particleUpdate.push_back(std::move(buoyancy));

        ParticleModule drag = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Drag);
        drag.floats["Coefficient"] = ConstFloat(0.5F);
        embers.particleUpdate.push_back(std::move(drag));
        ParticleModule wake = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ObjectWake);
        wake.floats["Radius"] = ConstFloat(0.8F);
        wake.floats["Strength"] = ConstFloat(1.5F);
        embers.particleUpdate.push_back(std::move(wake));
        ParticleModule collision = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CollisionPhysics);
        collision.floats["Bounce"] = ConstFloat(0.15F);
        collision.floats["Friction"] = ConstFloat(0.2F);
        collision.floats["RadiusScale"] = ConstFloat(0.5F);
        embers.particleUpdate.push_back(std::move(collision));

        ParticleModule col =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ColorOverLife);
        col.colors["Color"] = GradientColor({
            {0.0F, {1.0F, 0.7F, 0.25F}, 1.0F},
            {1.0F, {0.9F, 0.2F, 0.05F}, 0.0F},
        });
        embers.particleUpdate.push_back(std::move(col));

        ParticleModule renderer =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpriteRenderer);
        renderer.ints["Facing"] = 1;
        renderer.ints["Blend"] = 0;
        renderer.floats["StretchScale"] = ConstFloat(0.012F);
        renderer.floats["Emissive"] = ConstFloat(2.0F);
        embers.render.push_back(std::move(renderer));

        system.emitters.push_back(std::move(embers));
    }

    // One attached light per effect, rather than a point light for every flame sprite.
    {
        ParticleEmitterAsset light;
        light.name = "Firelight";
        light.space = Asset::ParticleSimSpace::Local;
        light.maxParticles = 1U;
        auto rate = Asset::MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
        rate.floats["Rate"] = ConstFloat(20.0F);
        light.emitterUpdate.push_back(std::move(rate));
        auto life = Asset::MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
        life.floats["Lifetime"] = ConstFloat(1.2F);
        light.particleSpawn.push_back(std::move(life));
        auto color = Asset::MakeDefaultParticleModule(3U, ParticleModuleType::ColorOverLife);
        color.colors["Color"] = GradientColor({
            {0.0F, {1.0F, 0.42F, 0.12F}, 0.1F},
            {0.15F, {1.0F, 0.45F, 0.15F}, 0.85F},
            {0.6F, {1.0F, 0.36F, 0.08F}, 1.0F},
            {0.92F, {1.0F, 0.40F, 0.1F}, 0.75F},
            {1.0F, {1.0F, 0.42F, 0.12F}, 0.0F},
        });
        light.particleUpdate.push_back(std::move(color));
        auto renderer = Asset::MakeDefaultParticleModule(4U, ParticleModuleType::LightRenderer);
        renderer.floats["Radius"] = ConstFloat(3.5F);
        renderer.floats["Intensity"] = ConstFloat(2.0F);
        light.render.push_back(std::move(renderer));
        system.emitters.push_back(std::move(light));
    }

    return system;
}

[[nodiscard]] ParticleSystemAsset BuildSmokeTemplate() {
    ParticleSystemAsset system;
    system.duration = 4.0F;
    system.looping = true;
    system.warmUpSeconds = 0.0F;
    system.fixedBounds = {{-5.0F, -0.5F, -5.0F}, {5.0F, 8.0F, 5.0F}};
    system.scalability[0] = {0.5F, 90U, 45.0F};
    system.scalability[1] = {0.75F, 200U, 75.0F};

    ParticleEmitterAsset emitter;
    emitter.name = "Smoke";
    emitter.maxParticles = 600U;

    std::uint32_t nextId = 1U;
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpawnRate);
        mod.floats["Rate"] = ConstFloat(28.0F);
        emitter.emitterUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ShapeCone);
        mod.floats["Angle"] = ConstFloat(15.0F);
        mod.floats["Length"] = ConstFloat(0.3F);
        mod.floats["Radius"] = ConstFloat(0.25F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::VelocityInCone);
        mod.floats["Angle"] = ConstFloat(18.0F);
        mod.floats["Speed"] = RandomFloat(1.0F, 1.8F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InheritOwnerVelocity);
        mod.floats["Scale"] = ConstFloat(0.85F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialLifetime);
        mod.floats["Lifetime"] = RandomFloat(2.0F, 3.2F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSize);
        mod.floats["Size"] = RandomFloat(0.45F, 0.75F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialRotation);
        mod.floats["Rotation"] = RandomFloat(0.0F, 360.0F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::InitialSpin);
        mod.floats["Spin"] = RandomFloat(-25.0F, 25.0F);
        emitter.particleSpawn.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Gravity);
        mod.vectors["Acceleration"] = ConstVec({0.0F, 0.4F, 0.0F});
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::Drag);
        mod.floats["Coefficient"] = ConstFloat(0.7F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CurlNoise);
        mod.floats["Strength"] = ConstFloat(1.2F);
        mod.floats["Frequency"] = ConstFloat(1.2F);
        mod.floats["Speed"] = ConstFloat(0.7F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ObjectWake);
        mod.floats["Radius"] = ConstFloat(1.5F);
        mod.floats["Strength"] = ConstFloat(2.5F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::CollisionPhysics);
        mod.floats["Bounce"] = ConstFloat(0.0F);
        mod.floats["Friction"] = ConstFloat(0.1F);
        mod.floats["RadiusScale"] = ConstFloat(0.45F);
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::ColorOverLife);
        mod.colors["Color"] = GradientColor({
            {0.0F, {0.87F, 0.88F, 0.9F}, 0.0F},
            {0.15F, {0.82F, 0.83F, 0.85F}, 0.65F},
            {0.7F, {0.72F, 0.73F, 0.75F}, 0.4F},
            {1.0F, {0.65F, 0.66F, 0.68F}, 0.0F},
        });
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod = Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SizeOverLife);
        mod.floats["Scale"] = CurveFloat({{0.0F, 0.6F}, {0.5F, 1.4F}, {1.0F, 2.4F}});
        emitter.particleUpdate.push_back(std::move(mod));
    }
    {
        ParticleModule mod =
            Asset::MakeDefaultParticleModule(nextId++, ParticleModuleType::SpriteRenderer);
        mod.ints["Facing"] = 1;
        mod.ints["Blend"] = 1;
        mod.ints["Lighting"] = 2;
        mod.strings["Texture"] = std::string(kSmokeFlipbookPath);
        mod.ints["Rows"] = mod.ints["Columns"] = kBuiltinFlipbookGrid;
        mod.ints["FrameBlend"] = 1;
        mod.floats["SoftDistance"] = ConstFloat(0.55F);
        emitter.render.push_back(std::move(mod));
    }

    system.emitters.push_back(std::move(emitter));
    return system;
}

[[nodiscard]] ParticleSystemAsset BuildHeatHazeTemplate() {
    auto system=BuildSmokeTemplate();
    auto& emitter=system.emitters.front();
    emitter.name="Heat Haze";
    emitter.maxParticles=64U;
    for (auto& mod:emitter.emitterUpdate) {
        if (mod.type==ParticleModuleType::SpawnRate) mod.floats["Rate"]=ConstFloat(12.0F);
    }
    const auto id=emitter.render.front().id;
    auto renderer=Asset::MakeDefaultParticleModule(id,ParticleModuleType::HeatDistortionRenderer);
    renderer.floats["Radius"]=ConstFloat(0.55F);
    renderer.floats["Intensity"]=ConstFloat(8.0F);
    emitter.render={std::move(renderer)};
    return system;
}

[[nodiscard]] ParticleSystemAsset BuildSpillFireTemplate() {
    ParticleSystemAsset system;
    system.duration = 4.0F;
    system.looping = true;
    system.fixedBounds = {{-5.0F,-8.0F,-5.0F},{5.0F,6.0F,5.0F}};
    system.scalability[0] = {0.45F,100U,40.0F};
    system.scalability[1] = {0.75F,240U,75.0F};
    const auto randomVec = [](Math::Vector3 minimum, Math::Vector3 maximum) {
        ParticleVectorInput value;
        value.kind = ParticleValueKind::RandomRange;
        value.min = minimum; value.max = maximum;
        return value;
    };
    std::uint32_t id = 1U;
    const auto module = [&](ParticleModuleType type) { return Asset::MakeDefaultParticleModule(id++,type); };
    ParticleEmitterAsset drops;
    drops.name = "Falling Droplets";
    drops.maxParticles = 160U;
    auto rate = module(ParticleModuleType::SpawnRate); rate.floats["Rate"] = ConstFloat(44.0F);
    drops.emitterUpdate.push_back(rate);
    auto shape = module(ParticleModuleType::ShapeSphere); shape.floats["Radius"] = ConstFloat(0.09F);
    drops.particleSpawn.push_back(shape);
    auto velocity = module(ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"] = randomVec({-0.55F,-0.8F,-0.55F},{0.55F,-0.15F,0.55F});
    drops.particleSpawn.push_back(velocity);
    auto life = module(ParticleModuleType::InitialLifetime); life.floats["Lifetime"] = ConstFloat(2.5F);
    drops.particleSpawn.push_back(life);
    auto size = module(ParticleModuleType::InitialSize); size.floats["Size"] = RandomFloat(0.07F,0.15F);
    drops.particleSpawn.push_back(size);
    auto color = module(ParticleModuleType::InitialColor); color.colors["Color"] = ConstColor({1.0F,0.48F,0.10F},0.8F);
    drops.particleSpawn.push_back(color);
    auto gravity = module(ParticleModuleType::Gravity); gravity.vectors["Acceleration"] = ConstVec({0.0F,-9.8F,0.0F});
    drops.particleUpdate.push_back(gravity);
    auto collision = module(ParticleModuleType::CollisionPhysics); collision.ints["KillOnHit"] = 1;
    collision.floats["Bounce"] = ConstFloat(0.0F);
    collision.floats["RadiusScale"] = ConstFloat(0.5F);
    drops.particleUpdate.push_back(collision);

    ParticleEmitterAsset flames;
    flames.name = "Surface Flames";
    flames.maxParticles = 350U;
    ParticleEmitterAsset smoke;
    smoke.name = "Impact Smoke";
    smoke.maxParticles = 220U;
    auto onFlame = module(ParticleModuleType::EventOnCollision);
    onFlame.strings["TargetEmitter"] = flames.name; onFlame.ints["Count"] = 3;
    drops.particleUpdate.push_back(onFlame);
    auto onSmoke = module(ParticleModuleType::EventOnCollision);
    onSmoke.strings["TargetEmitter"] = smoke.name; onSmoke.ints["Count"] = 1;
    drops.particleUpdate.push_back(onSmoke);
    auto dropRenderer = module(ParticleModuleType::SpriteRenderer);
    dropRenderer.ints["Facing"] = 1; dropRenderer.ints["Blend"] = 0;
    dropRenderer.floats["Emissive"] = ConstFloat(1.4F);
    dropRenderer.floats["SoftDistance"] = ConstFloat(0.04F);
    drops.render.push_back(dropRenderer);
    system.emitters.push_back(std::move(drops));

    rate = module(ParticleModuleType::SpawnRate); rate.floats["Rate"] = ConstFloat(0.0F);
    flames.emitterUpdate.push_back(rate);
    shape = module(ParticleModuleType::ShapeCylinder);
    shape.floats["Radius"] = ConstFloat(0.10F); shape.floats["Height"] = ConstFloat(0.03F);
    flames.particleSpawn.push_back(shape);
    velocity = module(ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"] = randomVec({-1.4F,0.02F,-1.4F},{1.4F,0.15F,1.4F});
    flames.particleSpawn.push_back(velocity);
    life = module(ParticleModuleType::InitialLifetime); life.floats["Lifetime"] = RandomFloat(1.4F,2.8F);
    flames.particleSpawn.push_back(life);
    size = module(ParticleModuleType::InitialSize); size.floats["Size"] = RandomFloat(0.45F,0.76F);
    flames.particleSpawn.push_back(size);
    gravity = module(ParticleModuleType::Gravity); gravity.vectors["Acceleration"] = ConstVec({0.0F,-0.7F,0.0F});
    flames.particleUpdate.push_back(gravity);
    auto drag = module(ParticleModuleType::Drag); drag.floats["Coefficient"] = ConstFloat(0.70F);
    flames.particleUpdate.push_back(drag);
    collision = module(ParticleModuleType::CollisionPhysics);
    collision.floats["Bounce"] = ConstFloat(0.0F); collision.floats["Friction"] = ConstFloat(0.025F);
    collision.floats["RadiusScale"] = ConstFloat(0.4F);
    flames.particleUpdate.push_back(collision);
    auto wake = module(ParticleModuleType::ObjectWake); wake.floats["Radius"] = ConstFloat(0.8F);
    wake.floats["Strength"] = ConstFloat(1.2F); flames.particleUpdate.push_back(wake);
    color = module(ParticleModuleType::ColorOverLife);
    color.colors["Color"] = GradientColor({{0.0F,{1,0.88F,0.65F},0.0F},
        {0.10F,{1,1,0.9F},0.57F},{0.48F,{1,0.83F,0.55F},0.38F},{1.0F,{1,0.42F,0.15F},0.0F}});
    flames.particleUpdate.push_back(color);
    auto curve = module(ParticleModuleType::SizeOverLife);
    curve.floats["Scale"] = CurveFloat({{0.0F,0.35F},{0.3F,1.0F},{0.85F,1.1F},{1.0F,0.3F}});
    flames.particleUpdate.push_back(curve);
    auto renderer = module(ParticleModuleType::SpriteRenderer);
    renderer.strings["Texture"] = std::string(kFireFlipbookPath);
    renderer.ints["Rows"] = renderer.ints["Columns"] = kBuiltinFlipbookGrid;
    renderer.ints["Facing"] = 1; renderer.ints["Blend"] = 0; renderer.ints["FrameBlend"] = 1;
    renderer.floats["Emissive"] = ConstFloat(0.85F);
    renderer.floats["SoftDistance"] = ConstFloat(0.15F);
    flames.render.push_back(renderer);
    system.emitters.push_back(std::move(flames));

    rate = module(ParticleModuleType::SpawnRate); rate.floats["Rate"] = ConstFloat(0.0F);
    smoke.emitterUpdate.push_back(rate);
    velocity = module(ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"] = randomVec({-0.3F,0.45F,-0.3F},{0.3F,0.8F,0.3F});
    smoke.particleSpawn.push_back(velocity);
    life = module(ParticleModuleType::InitialLifetime); life.floats["Lifetime"] = RandomFloat(2.0F,3.0F);
    smoke.particleSpawn.push_back(life);
    size = module(ParticleModuleType::InitialSize); size.floats["Size"] = RandomFloat(0.45F,0.65F);
    smoke.particleSpawn.push_back(size);
    auto rotation = module(ParticleModuleType::InitialRotation); rotation.floats["Rotation"] = RandomFloat(-30.0F,30.0F);
    smoke.particleSpawn.push_back(rotation);
    gravity = module(ParticleModuleType::Gravity); gravity.vectors["Acceleration"] = ConstVec({0.0F,0.32F,0.0F});
    smoke.particleUpdate.push_back(gravity);
    auto curl = module(ParticleModuleType::CurlNoise); curl.floats["Strength"] = ConstFloat(0.85F);
    curl.floats["Frequency"] = ConstFloat(1.5F); smoke.particleUpdate.push_back(curl);
    wake = module(ParticleModuleType::ObjectWake); wake.floats["Radius"] = ConstFloat(1.2F);
    smoke.particleUpdate.push_back(wake);
    collision = module(ParticleModuleType::CollisionPhysics);
    collision.floats["Bounce"] = ConstFloat(0.0F); collision.floats["Friction"] = ConstFloat(0.05F);
    collision.floats["RadiusScale"] = ConstFloat(0.45F);
    smoke.particleUpdate.push_back(collision);
    color = module(ParticleModuleType::ColorOverLife);
    color.colors["Color"] = GradientColor({{0.0F,{0.9F,0.9F,0.9F},0.0F},
        {0.22F,{0.85F,0.85F,0.85F},0.6F},{0.75F,{0.6F,0.6F,0.62F},0.3F},{1.0F,{0.52F,0.52F,0.55F},0.0F}});
    smoke.particleUpdate.push_back(color);
    curve = module(ParticleModuleType::SizeOverLife);
    curve.floats["Scale"] = CurveFloat({{0.0F,0.65F},{0.5F,1.5F},{1.0F,2.0F}});
    smoke.particleUpdate.push_back(curve);
    renderer = module(ParticleModuleType::SpriteRenderer);
    renderer.strings["Texture"] = std::string(kSmokeFlipbookPath);
    renderer.ints["Rows"] = renderer.ints["Columns"] = kBuiltinFlipbookGrid;
    renderer.ints["Facing"] = 1; renderer.ints["Blend"] = 1; renderer.ints["FrameBlend"] = 1;
    renderer.ints["Lighting"] = 2; renderer.floats["SoftDistance"] = ConstFloat(0.45F);
    smoke.render.push_back(renderer);
    system.emitters.push_back(std::move(smoke));
    return system;
}

// A one-shot original skill preset. Timing and look are all ordinary editable modules.
[[nodiscard]] ParticleSystemAsset BuildCinderRingsTemplate() {
    ParticleSystemAsset system;
    system.duration=6.0F;system.looping=false;system.fixedBounds={{-2.F,-0.5F,-2.F},{9.F,4.F,2.F}};
    // Preserve every single-particle sigil/ring burst on Low. Limit decorative density via cap.
    system.scalability[0]={1.F,48U,45.F};system.scalability[1]={1.F,96U,75.F};
    const auto randomVec=[](Math::Vector3 low,Math::Vector3 high){ParticleVectorInput v;v.kind=ParticleValueKind::RandomRange;v.min=low;v.max=high;return v;};
    const auto begin=[](std::string name,std::uint32_t cap){ParticleEmitterAsset e;e.name=std::move(name);e.maxParticles=cap;return e;};
    const auto append=[](std::vector<ParticleModule>& lane,ParticleModuleType type,std::uint32_t& id)->ParticleModule& {
        lane.push_back(Asset::MakeDefaultParticleModule(id++,type));return lane.back();};
    const auto burst=[&](ParticleEmitterAsset& e,std::uint32_t& id,float time,int count,float interval=0.F,int cycles=1){
        auto& b=append(e.emitterUpdate,ParticleModuleType::SpawnBurst,id);b.floats["Time"]=ConstFloat(time);b.floats["Interval"]=ConstFloat(interval);b.ints["Count"]=count;b.ints["Cycles"]=cycles;};
    const auto transform=[&](ParticleEmitterAsset& e,std::uint32_t& id,Math::Vector3 position,float angle=0.F){
        auto& m=append(e.particleSpawn,ParticleModuleType::SpawnTransform,id);m.vectors["Offset"]=ConstVec(position);m.vectors["Axis"]=ConstVec({1,0,0});m.floats["Angle"]=ConstFloat(angle);};
    const auto lifetime=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleFloatInput x){append(e.particleSpawn,ParticleModuleType::InitialLifetime,id).floats["Lifetime"]=std::move(x);};
    const auto motion=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleVectorInput v){append(e.particleSpawn,ParticleModuleType::InitialVelocity,id).vectors["Velocity"]=std::move(v);};
    const auto color=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleColorInput gradient){append(e.particleUpdate,ParticleModuleType::ColorOverLife,id).colors["Color"]=std::move(gradient);};
    const auto arc=[&](ParticleEmitterAsset& e,std::uint32_t& id,Math::Vector3 axis,ParticleFloatInput radius,ParticleFloatInput width,float angle,float noise,float energy,Math::Vector3 core){
        auto& r=append(e.render,ParticleModuleType::ArcRenderer,id);r.vectors["Axis"]=ConstVec(axis);r.ints["AxisSpace"]=1;r.vectors["CoreTint"]=ConstVec(core);r.floats["Radius"]=std::move(radius);r.floats["Width"]=std::move(width);r.floats["ArcDegrees"]=ConstFloat(angle);r.floats["Noise"]=ConstFloat(noise);r.floats["NoiseSpeed"]=ConstFloat(8.F);r.floats["Emissive"]=ConstFloat(energy);r.floats["SoftDistance"]=ConstFloat(0.02F);};
    const auto light=[&](ParticleEmitterAsset& e,std::uint32_t& id,float radius,float intensity){auto& r=append(e.render,ParticleModuleType::LightRenderer,id);r.floats["Radius"]=ConstFloat(radius);r.floats["Intensity"]=ConstFloat(intensity);};
    const auto collide=[&](ParticleEmitterAsset& e,std::uint32_t& id,float bounce){auto& c=append(e.particleUpdate,ParticleModuleType::CollisionPhysics,id);c.floats["Bounce"]=ConstFloat(bounce);c.floats["Friction"]=ConstFloat(0.3F);c.floats["RadiusScale"]=ConstFloat(0.35F);};
    const auto sprite=[&](ParticleEmitterAsset& e,std::uint32_t& id,std::string_view texture,float emissions,int blend,int lighting){
        auto& r=append(e.render,ParticleModuleType::SpriteRenderer,id);r.ints["Facing"]=1;r.ints["Blend"]=blend;r.ints["Lighting"]=lighting;r.floats["Emissive"]=ConstFloat(emissions);r.floats["SoftDistance"]=ConstFloat(0.15F);
        if(!texture.empty()){r.strings["Texture"]=std::string(texture);r.ints["Rows"]=r.ints["Columns"]=kBuiltinFlipbookGrid;r.ints["FrameBlend"]=1;}};
    const auto fireTint=[](){return GradientColor({{0.F,{1.F,0.75F,0.18F},0.75F},{0.22F,{1.F,0.31F,0.04F},0.9F},{0.72F,{1.F,0.09F,0.01F},0.45F},{1.F,{0.65F,0.03F,0.005F},0.F}});};
    {
        auto e=begin("Ignition Sigil",2U);std::uint32_t id=1;
        burst(e,id,0,1);append(e.particleSpawn,ParticleModuleType::ShapePoint,id);transform(e,id,{0,0.055F,0});lifetime(e,id,ConstFloat(1.45F));
        append(e.particleSpawn,ParticleModuleType::InitialSpin,id).floats["Spin"]=ConstFloat(130.F);
        color(e,id,GradientColor({{0,{1,0.08F,0.015F},0},{0.12F,{1,0.27F,0.045F},1},{0.65F,{1,0.15F,0.015F},0.95F},{1,{0.6F,0.02F,0},0}}));
        arc(e,id,{0,1,0},CurveFloat({{0,0.25F},{0.4F,0.92F},{1,1.35F}}),CurveFloat({{0,0.12F},{0.4F,0.28F},{1,0.08F}}),360.F,0.8F,1.7F,{1,0.43F,0.045F});
        arc(e,id,{0,1,0},CurveFloat({{0,0.14F},{0.4F,0.72F},{1,1.05F}}),ConstFloat(0.12F),-270.F,0.6F,1.5F,{1,0.68F,0.16F});
        system.emitters.push_back(std::move(e));
    }
    {
        auto e=begin("Ignition Light",2U);std::uint32_t id=1;burst(e,id,0,1);append(e.particleSpawn,ParticleModuleType::ShapePoint,id);transform(e,id,{0,0.42F,0});lifetime(e,id,ConstFloat(1.5F));
        color(e,id,GradientColor({{0,{1,0.05F,0.005F},0},{0.2F,{1,0.12F,0.01F},1},{0.7F,{1,0.055F,0.005F},0.8F},{1,{1,0.04F,0},0}}));light(e,id,3.2F,5.F);system.emitters.push_back(std::move(e));
    }
    {
        auto e=begin("Rolling Cinder Arcs",6U);std::uint32_t id=1;burst(e,id,0.9F,1,0.42F,3);append(e.particleSpawn,ParticleModuleType::ShapePoint,id);transform(e,id,{0,1.02F,0});lifetime(e,id,ConstFloat(1.7F));motion(e,id,ConstVec({3.7F,0,0}));
        append(e.particleSpawn,ParticleModuleType::InitialSpin,id).floats["Spin"]=ConstFloat(-260.F);
        color(e,id,GradientColor({{0,{1,0.17F,0.025F},0.25F},{0.08F,{1,0.24F,0.035F},1},{0.7F,{1,0.1F,0.01F},0.95F},{1,{0.8F,0.02F,0},0}}));
        arc(e,id,{0,0,1},CurveFloat({{0,0.45F},{0.15F,0.94F},{1,0.96F}}),CurveFloat({{0,0.24F},{0.2F,0.43F},{1,0.15F}}),360.F,0.86F,1.8F,{1,0.43F,0.055F});
        arc(e,id,{0,0,1},CurveFloat({{0,0.36F},{0.18F,0.86F},{1,0.86F}}),ConstFloat(0.15F),-225.F,0.75F,1.6F,{1,0.72F,0.18F});
        light(e,id,2.8F,4.2F);system.emitters.push_back(std::move(e));
    }
    {
        auto e=begin("Wheel Flame Fragments",220U);std::uint32_t id=1;burst(e,id,0.9F,70,0.42F,3);
        auto& shape=append(e.particleSpawn,ParticleModuleType::ShapeTorus,id);shape.floats["MajorRadius"]=ConstFloat(0.73F);shape.floats["MinorRadius"]=ConstFloat(0.12F);
        transform(e,id,{0,1.03F,0},90.F);motion(e,id,randomVec({2.65F,-0.25F,-0.3F},{4.05F,0.65F,0.3F}));lifetime(e,id,RandomFloat(0.48F,1.1F));append(e.particleSpawn,ParticleModuleType::InitialSize,id).floats["Size"]=RandomFloat(0.30F,0.55F);append(e.particleSpawn,ParticleModuleType::InitialRotation,id).floats["Rotation"]=RandomFloat(0,360);
        append(e.particleUpdate,ParticleModuleType::Gravity,id).vectors["Acceleration"]=ConstVec({0,0.6F,0});collide(e,id,0.F);color(e,id,fireTint());
        append(e.particleUpdate,ParticleModuleType::SizeOverLife,id).floats["Scale"]=CurveFloat({{0,0.6F},{0.25F,1.4F},{1,2.0F}});sprite(e,id,kFireFlipbookPath,1.4F,0,0);system.emitters.push_back(std::move(e));
    }
    {
        auto e=begin("Radiant Embers",260U);std::uint32_t id=1;burst(e,id,0.9F,75,0.42F,3);
        auto& shape=append(e.particleSpawn,ParticleModuleType::ShapeTorus,id);shape.floats["MajorRadius"]=ConstFloat(0.72F);shape.floats["MinorRadius"]=ConstFloat(0.12F);
        transform(e,id,{0,1.07F,0},90.F);motion(e,id,randomVec({1.4F,-0.9F,-1.1F},{5.5F,2.4F,1.1F}));lifetime(e,id,RandomFloat(0.6F,1.4F));append(e.particleSpawn,ParticleModuleType::InitialSize,id).floats["Size"]=RandomFloat(0.025F,0.065F);
        append(e.particleUpdate,ParticleModuleType::Gravity,id).vectors["Acceleration"]=ConstVec({0,-5.F,0});append(e.particleUpdate,ParticleModuleType::Drag,id).floats["Coefficient"]=ConstFloat(0.5F);collide(e,id,0.25F);color(e,id,fireTint());sprite(e,id,{},2.8F,0,0);system.emitters.push_back(std::move(e));
    }
    // Three overlapping residual segments are independent, editable emitter stages.
    for(int segment=0;segment<3;++segment) {
        auto e=begin("Ground Cinders "+std::to_string(segment+1),96U);std::uint32_t id=1;
        burst(e,id,1.25F+0.48F*segment,68);auto& shape=append(e.particleSpawn,ParticleModuleType::ShapeBox,id);shape.vectors["Size"]=ConstVec({2.25F,0.04F,0.5F});transform(e,id,{1.1F+1.65F*segment,0.10F,0});motion(e,id,randomVec({-0.12F,0.28F,-0.13F},{0.15F,0.88F,0.13F}));lifetime(e,id,RandomFloat(1.8F,3.1F));append(e.particleSpawn,ParticleModuleType::InitialSize,id).floats["Size"]=RandomFloat(0.45F,0.8F);append(e.particleSpawn,ParticleModuleType::InitialRotation,id).floats["Rotation"]=RandomFloat(0,360);
        append(e.particleUpdate,ParticleModuleType::Gravity,id).vectors["Acceleration"]=ConstVec({0,0.18F,0});collide(e,id,0);color(e,id,fireTint());append(e.particleUpdate,ParticleModuleType::SizeOverLife,id).floats["Scale"]=CurveFloat({{0,0.6F},{0.3F,1.25F},{1,0.55F}});sprite(e,id,kFireFlipbookPath,1.5F,0,0);
        auto& heat=append(e.render,ParticleModuleType::HeatDistortionRenderer,id);heat.floats["Radius"]=ConstFloat(0.18F);heat.floats["Intensity"]=ConstFloat(2.F);system.emitters.push_back(std::move(e));
    }
    {
        auto e=begin("Dissipating Smoke",90U);std::uint32_t id=1;burst(e,id,2.05F,42);
        auto& shape=append(e.particleSpawn,ParticleModuleType::ShapeBox,id);shape.vectors["Size"]=ConstVec({4.8F,0.08F,0.45F});transform(e,id,{2.8F,0.2F,0});motion(e,id,randomVec({-0.15F,0.25F,-0.2F},{0.2F,0.75F,0.2F}));lifetime(e,id,RandomFloat(1.5F,2.65F));append(e.particleSpawn,ParticleModuleType::InitialSize,id).floats["Size"]=RandomFloat(0.32F,0.65F);
        auto& flow=append(e.particleUpdate,ParticleModuleType::FluidFlow,id);flow.vectors["WindVelocity"]=ConstVec({0.23F,0,0.1F});flow.floats["Buoyancy"]=ConstFloat(0.8F);flow.floats["Turbulence"]=ConstFloat(0.6F);
        collide(e,id,0);color(e,id,GradientColor({{0,{0.38F,0.29F,0.23F},0},{0.18F,{0.4F,0.35F,0.3F},0.13F},{0.65F,{0.43F,0.4F,0.38F},0.1F},{1,{0.4F,0.4F,0.4F},0}}));append(e.particleUpdate,ParticleModuleType::SizeOverLife,id).floats["Scale"]=CurveFloat({{0,0.6F},{1,2.6F}});sprite(e,id,kSmokeFlipbookPath,0.6F,1,2);system.emitters.push_back(std::move(e));
    }
    return system;
}


// Original staged celestial effect. Each stage remains a normal editable emitter.
[[nodiscard]] ParticleSystemAsset BuildAstralRuptureTemplate() {
    ParticleSystemAsset system;
    system.duration=8.5F;system.looping=false;
    system.fixedBounds={{-5.F,-0.5F,-5.F},{11.F,9.F,5.F}};
    system.scalability[0]={1.F,48U,45.F};system.scalability[1]={1.F,96U,75.F};
    const Math::Color gold{1.F,0.55F,0.07F},blue{0.06F,0.35F,1.F};
    const Math::Vector3 goldCore{1.F,0.88F,0.36F},blueCore{0.16F,0.65F,1.F};
    const auto randomVec=[](Math::Vector3 low,Math::Vector3 high){ParticleVectorInput v;v.kind=ParticleValueKind::RandomRange;v.min=low;v.max=high;return v;};
    const auto append=[](std::vector<ParticleModule>& lane,ParticleModuleType type,std::uint32_t& id)->ParticleModule& {
        lane.push_back(Asset::MakeDefaultParticleModule(id++,type));return lane.back();};
    const auto begin=[&](std::string name,std::uint32_t cap,float time,int count,ParticleFloatInput life,Math::Vector3 pos,
                         ParticleModuleType shape=ParticleModuleType::ShapePoint,float shapeRadius=0.2F,float interval=0.F,int cycles=1) {
        ParticleEmitterAsset e;e.name=std::move(name);e.maxParticles=cap;std::uint32_t id=1;
        auto& b=append(e.emitterUpdate,ParticleModuleType::SpawnBurst,id);b.floats["Time"]=ConstFloat(time);b.ints["Count"]=count;b.ints["Cycles"]=cycles;b.floats["Interval"]=ConstFloat(interval);
        auto& sh=append(e.particleSpawn,shape,id);
        if(shape==ParticleModuleType::ShapeSphere)sh.floats["Radius"]=ConstFloat(shapeRadius);
        if(shape==ParticleModuleType::ShapeTorus){sh.floats["MajorRadius"]=ConstFloat(shapeRadius);sh.floats["MinorRadius"]=ConstFloat(0.12F);}
        append(e.particleSpawn,ParticleModuleType::SpawnTransform,id).vectors["Offset"]=ConstVec(pos);
        append(e.particleSpawn,ParticleModuleType::InitialLifetime,id).floats["Lifetime"]=std::move(life);
        return e;
    };
    const auto tint=[&](ParticleEmitterAsset& e,std::uint32_t& id,Math::Color hue,float alpha=1.F,float sustain=0.72F) {
        append(e.particleUpdate,ParticleModuleType::ColorOverLife,id).colors["Color"]=
            GradientColor({{0.F,hue,0.04F},{0.08F,hue,alpha},{sustain,hue,alpha},{1.F,hue,0.F}});};
    const auto render=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleModuleType kind,ParticleVectorInput axis,
                          ParticleFloatInput extent,ParticleFloatInput width,Math::Vector3 core,float energy,float noise,float phase,float arcDegrees=360.F) {
        auto& r=append(e.render,kind,id);r.vectors["Axis"]=std::move(axis);r.ints["AxisSpace"]=1;
        r.floats[kind==ParticleModuleType::BeamRenderer?"Length":"Radius"]=std::move(extent);
        r.floats["Width"]=std::move(width);r.vectors["CoreTint"]=ConstVec(core);
        r.floats["Emissive"]=ConstFloat(energy);r.floats["Noise"]=ConstFloat(noise);
        r.floats["NoiseSpeed"]=ConstFloat(phase);r.floats["SoftDistance"]=ConstFloat(0.035F);
        if(kind==ParticleModuleType::ArcRenderer)r.floats["ArcDegrees"]=ConstFloat(arcDegrees);};
    const auto light=[&](ParticleEmitterAsset& e,std::uint32_t& id,float radius,float power) {
        auto& r=append(e.render,ParticleModuleType::LightRenderer,id);
        r.floats["Radius"]=ConstFloat(radius);r.floats["Intensity"]=ConstFloat(power);};
    const auto sprite=[&](ParticleEmitterAsset& e,std::uint32_t& id,float energy,int facing=1,bool smoke=false) {
        auto& r=append(e.render,ParticleModuleType::SpriteRenderer,id);
        r.ints["Facing"]=facing;r.ints["Blend"]=smoke?1:0;r.floats["Emissive"]=ConstFloat(energy);r.floats["SoftDistance"]=ConstFloat(smoke?0.4F:0.09F);
        if(facing==2)r.floats["StretchScale"]=ConstFloat(0.12F);
        if(smoke){r.strings["Texture"]=std::string(kSmokeFlipbookPath);r.ints["Rows"]=r.ints["Columns"]=kBuiltinFlipbookGrid;r.ints["FrameBlend"]=1;r.ints["Lighting"]=2;}};
    const auto spin=[&](ParticleEmitterAsset& e,std::uint32_t& id,float rate,float start=0.F) {
        append(e.particleSpawn,ParticleModuleType::InitialRotation,id).floats["Rotation"]=ConstFloat(start);
        append(e.particleSpawn,ParticleModuleType::InitialSpin,id).floats["Spin"]=ConstFloat(rate);};
    const auto motion=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleVectorInput v) {
        append(e.particleSpawn,ParticleModuleType::InitialVelocity,id).vectors["Velocity"]=std::move(v);};
    const auto size=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleFloatInput s) {
        append(e.particleSpawn,ParticleModuleType::InitialSize,id).floats["Size"]=std::move(s);};
    const auto scale=[&](ParticleEmitterAsset& e,std::uint32_t& id,ParticleFloatInput s) {
        append(e.particleUpdate,ParticleModuleType::SizeOverLife,id).floats["Scale"]=std::move(s);};
    const auto collide=[&](ParticleEmitterAsset& e,std::uint32_t& id,float bounce) {
        auto& c=append(e.particleUpdate,ParticleModuleType::CollisionPhysics,id);
        c.floats["Bounce"]=ConstFloat(bounce);c.floats["Friction"]=ConstFloat(0.36F);c.floats["RadiusScale"]=ConstFloat(0.28F);};
    const auto add=[&](ParticleEmitterAsset e){system.emitters.push_back(std::move(e));};
    using T=ParticleModuleType;
    // 1: ground anticipation, gold outer ring and a thin rotating blue inner ring.
    {
        auto e=begin("Astral Seal",2,0.F,1,ConstFloat(1.85F),{0,0.07F,0});std::uint32_t id=10;
        spin(e,id,120);tint(e,id,gold);
        render(e,id,T::ArcRenderer,ConstVec({0,1,0}),CurveFloat({{0,0.24F},{0.33F,1.5F},{1,2.0F}}),ConstFloat(0.18F),goldCore,1.6F,0.35F,7.F);
        render(e,id,T::ArcRenderer,ConstVec({0,1,0}),CurveFloat({{0,0.12F},{0.33F,1.15F},{1,1.64F}}),ConstFloat(0.08F),goldCore,1.5F,0.15F,4.F,-285.F);
        light(e,id,4.5F,6.F);add(std::move(e));
    }
    {
        auto e=begin("Azure Seal",2,0.18F,1,ConstFloat(1.55F),{0,0.09F,0});std::uint32_t id=10;
        spin(e,id,-170,80);tint(e,id,blue);
        render(e,id,T::ArcRenderer,ConstVec({0,1,0}),CurveFloat({{0,0.13F},{0.4F,0.95F},{1,1.7F}}),ConstFloat(0.11F),blueCore,1.8F,0.32F,8.F,260.F);add(std::move(e));
    }
    // 2: vertical golden cascade; independently expanding filaments instead of one flat billboard.
    for(int j=0;j<3;++j){
        auto e=begin("Rising Light "+std::to_string(j+1),2,0.72F+0.1F*j,1,ConstFloat(1.7F+0.13F*j),
                     {static_cast<float>(j-1)*0.23F,0.1F,0});std::uint32_t id=10;
        tint(e,id,j==1?blue:gold,0.82F);spin(e,id,65.F*(j-1),45.F*j);
        render(e,id,T::BeamRenderer,ConstVec({0.10F*(j-1),1,0.05F*(j-1)}),
            CurveFloat({{0,0.12F},{0.25F,4.9F},{0.8F,5.1F},{1,0.6F}}),
            CurveFloat({{0,0.12F},{0.16F,1.04F},{0.72F,0.75F},{1,0.08F}}),
            j==1?blueCore:goldCore,1.35F,0.72F,10.F);add(std::move(e));
    }
    // Rising particles have real motion and collision; limited decorative density on Low.
    {
        auto e=begin("Rising Stardust",240,0.7F,70,RandomFloat(0.8F,1.65F),{0,0.1F,0},T::ShapeTorus,1.05F,0.24F,3);std::uint32_t id=10;
        motion(e,id,randomVec({-0.6F,1.75F,-0.6F},{0.6F,4.8F,0.6F}));size(e,id,RandomFloat(0.025F,0.105F));tint(e,id,gold,0.87F);
        append(e.particleUpdate,T::Drag,id).floats["Coefficient"]=ConstFloat(0.55F);collide(e,id,0.08F);sprite(e,id,2.2F,1);add(std::move(e));
    }
    // 3: compact bright core with distinct blue and gold orbit planes.
    {
        auto e=begin("Luminous Core",2,1.25F,1,ConstFloat(3.25F),{0,3.15F,0});std::uint32_t id=10;
        size(e,id,ConstFloat(0.96F));scale(e,id,CurveFloat({{0,0.12F},{0.22F,1.F},{0.55F,1.32F},{0.82F,0.82F},{1,0.1F}}));
        tint(e,id,Math::Color{1.F,0.77F,0.22F},0.92F);sprite(e,id,3.4F);light(e,id,5.5F,7.F);add(std::move(e));
    }
    {
        auto e=begin("Core Corona",2,1.25F,1,ConstFloat(3.1F),{0,3.15F,0});std::uint32_t id=10;
        size(e,id,ConstFloat(2.5F));scale(e,id,CurveFloat({{0,0.2F},{0.2F,0.95F},{0.6F,1.22F},{1,0.12F}}));
        tint(e,id,{0.26F,0.59F,1.F},0.23F);sprite(e,id,1.05F);add(std::move(e));
    }
    for(int j=0;j<4;++j){
        const Math::Vector3 axes[]={{0,0,1},{0.65F,0.50F,0.55F},{-0.6F,0.65F,0.46F},{0.05F,1.F,0.18F}};
        auto e=begin("Orbit Filament "+std::to_string(j+1),2,1.35F+0.09F*j,1,ConstFloat(3.1F-0.05F*j),{0,3.15F,0});std::uint32_t id=10;
        spin(e,id,(j%2? -1.F:1.F)*(95.F+30.F*j),70.F*j);tint(e,id,j%2?blue:gold,0.86F);
        render(e,id,T::ArcRenderer,ConstVec(axes[j]),CurveFloat({{0,0.23F},{0.2F,1.21F+0.17F*j},{0.55F,1.64F+0.18F*j},{1,0.55F}}),
            CurveFloat({{0,0.08F},{0.2F,0.30F},{0.72F,0.25F},{1,0.04F}}),j%2?blueCore:goldCore,1.8F,0.50F,11.F,j%2?-255.F:330.F);
        // A narrow adjacent phase band gives depth without replacing the broad orbit.
        render(e,id,T::ArcRenderer,ConstVec(axes[j]),CurveFloat({{0,0.2F},{0.2F,1.03F+0.17F*j},{0.55F,1.43F+0.18F*j},{1,0.38F}}),
            CurveFloat({{0,0.03F},{0.2F,0.08F},{0.72F,0.06F},{1,0.02F}}),j%2?blueCore:goldCore,1.5F,0.72F,9.F,j%2?-155.F:210.F);
        add(std::move(e));
    }
    {
        auto e=begin("Radial Energy Threads",6,1.75F,5,ConstFloat(1.65F),{0,3.15F,0});std::uint32_t id=10;tint(e,id,blue,0.75F);
        render(e,id,T::BeamRenderer,randomVec({-1.F,-0.35F,-0.65F},{1.F,0.85F,0.65F}),RandomFloat(1.45F,2.85F),
            CurveFloat({{0,0.05F},{0.3F,0.2F},{1,0.035F}}),blueCore,1.25F,0.85F,15.F);add(std::move(e));
    }
    // 4: luminous stream from core toward the floor target. Independently phased
    // tight gold core, broad halo, and narrower blue secondary filaments.
    for(int j=0;j<3;++j){
        auto e=begin("Directed Stream "+std::to_string(j+1),2,3.0F+0.07F*j,1,ConstFloat(1.95F),{0,3.15F,0.24F*(j-1)});std::uint32_t id=10;
        tint(e,id,j==2?blue:gold,j==0?0.75F:0.92F);spin(e,id,30.F*j,60.F*j);
        render(e,id,T::BeamRenderer,ConstVec({5.65F,-3.05F,j==2?0.4F:0.F}),
            CurveFloat({{0,0.1F},{0.19F,6.42F},{0.82F,6.42F},{1,5.7F}}),
            CurveFloat({{0,0.05F},{0.18F,j==0?2.1F:j==1?0.65F:0.48F},{0.72F,j==0?1.65F:j==1?0.52F:0.38F},{1,0.04F}}),
            j==2?blueCore:goldCore,j==0?0.95F:2.2F,j==0?0.88F:0.52F,12.F+3.F*j);
        add(std::move(e));
    }
    // 5: ground impact, expanding layered dome silhouette and separate floor rings.
    const Math::Vector3 impact{5.65F,0.10F,0.F};
    for(int j=0;j<3;++j){
        auto e=begin("Impact Wave "+std::to_string(j+1),2,3.40F+0.11F*j,1,ConstFloat(1.35F+0.18F*j),
                     {impact.x,impact.y+0.42F*j,0});std::uint32_t id=10;
        spin(e,id,45.F*(j-1));tint(e,id,j==2?blue:gold,0.92F);
        render(e,id,T::ArcRenderer,ConstVec({0,1,0}),
            CurveFloat({{0,0.2F},{0.23F,2.2F-0.35F*j},{0.75F,3.6F-0.65F*j},{1,4.2F-0.7F*j}}),
            CurveFloat({{0,0.25F},{0.2F,0.43F},{1,0.10F}}),j==2?blueCore:goldCore,2.2F,0.35F,8.F);
        if(j==0)light(e,id,6.F,12.F);add(std::move(e));
    }
    // Two crossed rising half-circles form a readable dome silhouette; each
    // arch has its own color layer but shares the same bounded arc budget.
    for(int j=0;j<2;++j){
        auto e=begin("Impact Dome "+std::to_string(j+1),2,3.46F+0.1F*j,1,ConstFloat(1.15F),impact);std::uint32_t id=10;
        tint(e,id,j?blue:gold,0.88F,0.55F);
        render(e,id,T::ArcRenderer,ConstVec(j?Math::Vector3{1,0,0}:Math::Vector3{0,0,1}),
            CurveFloat({{0,0.1F},{0.2F,1.5F},{0.65F,2.55F},{1,3.25F}}),
            CurveFloat({{0,0.13F},{0.2F,0.35F},{1,0.065F}}),j?blueCore:goldCore,1.65F,0.5F,9.F,180.F);
        add(std::move(e));
    }
    {
        auto e=begin("Impact Flash",2,3.42F,1,ConstFloat(0.52F),{impact.x,0.82F,0});std::uint32_t id=10;
        size(e,id,ConstFloat(3.1F));scale(e,id,CurveFloat({{0,0.15F},{0.17F,1.0F},{0.55F,1.38F},{1,1.6F}}));
        tint(e,id,{1.F,0.74F,0.24F},0.65F,0.2F);sprite(e,id,2.1F);light(e,id,4.5F,8.F);add(std::move(e));
    }
    {
        auto e=begin("Impact Column",2,3.41F,1,ConstFloat(0.95F),impact);std::uint32_t id=10;tint(e,id,gold,0.92F);
        render(e,id,T::BeamRenderer,ConstVec({0,1,0}),CurveFloat({{0,0.2F},{0.18F,4.8F},{1,0.9F}}),
            CurveFloat({{0,0.2F},{0.19F,1.5F},{1,0.15F}}),goldCore,2.4F,0.75F,12.F);add(std::move(e));
    }
    {
        auto e=begin("Impact Glitter",420,3.4F,145,RandomFloat(0.75F,1.8F),impact,T::ShapeSphere,0.22F,0.33F,3);std::uint32_t id=10;
        motion(e,id,randomVec({-4.1F,1.2F,-4.1F},{4.1F,6.6F,4.1F}));size(e,id,RandomFloat(0.04F,0.095F));tint(e,id,gold,0.88F);
        append(e.particleUpdate,T::Gravity,id).vectors["Acceleration"]=ConstVec({0,-7.5F,0});
        append(e.particleUpdate,T::Drag,id).floats["Coefficient"]=ConstFloat(0.42F);collide(e,id,0.3F);sprite(e,id,2.4F,1);add(std::move(e));
    }
    {
        auto e=begin("Azure Fragments",150,3.45F,70,RandomFloat(0.6F,1.25F),impact,T::ShapeSphere,0.34F,0.24F,2);std::uint32_t id=10;
        motion(e,id,randomVec({-3.1F,0.5F,-3.1F},{3.1F,4.8F,3.1F}));size(e,id,RandomFloat(0.035F,0.09F));tint(e,id,blue,0.85F);
        append(e.particleUpdate,T::Gravity,id).vectors["Acceleration"]=ConstVec({0,-6.F,0});collide(e,id,0.16F);sprite(e,id,1.8F,1);add(std::move(e));
    }
    {
        auto e=begin("Impact Dust",96,3.48F,74,RandomFloat(1.45F,2.6F),impact,T::ShapeTorus,0.65F);std::uint32_t id=10;
        motion(e,id,randomVec({-1.9F,0.22F,-1.9F},{1.9F,1.2F,1.9F}));size(e,id,RandomFloat(0.42F,0.76F));
        tint(e,id,{0.43F,0.39F,0.31F},0.32F,0.54F);
        scale(e,id,CurveFloat({{0,0.5F},{0.4F,1.45F},{1,2.2F}}));
        append(e.particleUpdate,T::Drag,id).floats["Coefficient"]=ConstFloat(0.8F);collide(e,id,0.F);sprite(e,id,0.4F,1,true);add(std::move(e));
    }
    return system;
}

} // namespace

const std::vector<ParticleTemplateInfo>& GetParticleTemplates() noexcept {
    static const std::vector<ParticleTemplateInfo> templates{
        {ParticleTemplateKind::Empty, "Empty", "Minimal single-emitter particle system with sprite output."},
        {ParticleTemplateKind::Fountain, "Fountain", "Arcing fountain stream with gravity and alpha fade."},
        {ParticleTemplateKind::Sparks, "Sparks", "Velocity-aligned glowing spark bursts and spray."},
        {ParticleTemplateKind::Fire, "Fire", "Animated gas flames, rising embers and bounded firelight."},
        {ParticleTemplateKind::Smoke, "Smoke", "Rising expanding soft-faded smoke plume."},
        {ParticleTemplateKind::SpillFire, "Spill Fire", "Falling burning droplets spread flames and smoke on actual scene collision."},
        {ParticleTemplateKind::HeatHaze, "Heat Haze", "Transparent local heat refraction with collision-aware rising air."},
        {ParticleTemplateKind::CinderRings, "Cinder Rings", "One-shot gathering fire sigil, rolling illuminated rings, sparks, ground embers and smoke."},
        {ParticleTemplateKind::AstralRupture, "Astral Rupture", "Layered celestial seal, rising energy, orbiting rings, sweeping energy stream and impact waves."},
    };
    return templates;
}

ParticleSystemAsset CreateParticleTemplate(const ParticleTemplateKind kind) {
    switch (kind) {
        case ParticleTemplateKind::Empty: return BuildEmptyTemplate();
        case ParticleTemplateKind::Fountain: return BuildFountainTemplate();
        case ParticleTemplateKind::Sparks: return BuildSparksTemplate();
        case ParticleTemplateKind::Fire: return BuildFireTemplate();
        case ParticleTemplateKind::Smoke: return BuildSmokeTemplate();
        case ParticleTemplateKind::SpillFire: return BuildSpillFireTemplate();
        case ParticleTemplateKind::HeatHaze: return BuildHeatHazeTemplate();
        case ParticleTemplateKind::CinderRings: return BuildCinderRingsTemplate();
        case ParticleTemplateKind::AstralRupture: return BuildAstralRuptureTemplate();
    }
    return BuildEmptyTemplate();
}

} // namespace AE::VFX
