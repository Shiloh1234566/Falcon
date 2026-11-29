#include "Network/ServerNetworkHandler.h"
#include "Server/ServerPaths.h"
#include "World/Actor/Definition/EntityDefinitions.h"
#include "World/Actor/ServerActor.h"
#include "World/Level/Block/VanillaBlocks.h"
#include "World/Level/Chunk/LevelChunk.h"
#include "World/Level/Level.h"
#include "World/Level/World.h"
#include "World/Level/WorldManager.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
    // a projectile never loads a chunk for itself: one about to fly into a chunk not in memory, or already in one,
    // waits with its motion until that chunk is loaded again, then flies on; it still expires while it waits
    const float TOLERANCE = 1.0e-4f;

    void require(bool condition, const std::string &message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    ServerActor &launch(ServerNetworkHandler &owner, Level &level, const std::string &identifier,
                        const Vector3f &position, const Vector3f &motion) {
        ServerActor *actor = owner.spawnActor(level, identifier, position);
        require(actor != nullptr, "no fixture " + identifier);
        actor->setProjectile(true);
        actor->setRotation(Vector3f(0.0f, 0.0f, 0.0f));
        actor->setMotion(motion);
        return *actor;
    }

    bool closeTo(const Vector3f &actual, const Vector3f &expected) {
        return std::fabs(actual.x - expected.x) < TOLERANCE && std::fabs(actual.y - expected.y) < TOLERANCE
               && std::fabs(actual.z - expected.z) < TOLERANCE;
    }

    std::string describe(const Vector3f &value) {
        return std::to_string(value.x) + " " + std::to_string(value.y) + " " + std::to_string(value.z);
    }

    // an arrow whose next step crosses into chunk (0, 1), not in memory: it waits at z 14.5 without loading the
    // chunk, then covers the same 3 blocks the first tick after the chunk comes back
    void waitsAtTheEdge(ServerNetworkHandler &owner, Level &level) {
        ServerActor &arrow = launch(owner, level, "minecraft:arrow", Vector3f(0.5f, 200.5f, 14.5f),
                                    Vector3f(0.0f, 0.0f, 3.0f));
        const int64_t id = arrow.getUniqueId();
        for (int32_t tick = 0; tick < 40; ++tick) {
            owner.tickActors();
            require(!level.isChunkResident(0, 1), "tick " + std::to_string(tick + 1) + " loaded chunk (0, 1)");
        }
        require(owner.getActor(id) == &arrow, "the waiting arrow was removed");
        require(closeTo(arrow.getPosition(), Vector3f(0.5f, 200.5f, 14.5f)),
                "the waiting arrow moved to " + describe(arrow.getPosition()));
        require(closeTo(arrow.getMotion(), Vector3f(0.0f, 0.0f, 3.0f)),
                "the waiting arrow's motion became " + describe(arrow.getMotion()));

        level.insertChunk(LevelChunk(0, 1));
        owner.tickActors();
        require(closeTo(arrow.getPosition(), Vector3f(0.5f, 200.5f, 17.5f)),
                "after the chunk loaded the arrow is at " + describe(arrow.getPosition()) + ", want 0.5 200.5 17.5");
        owner.tickActors();
        require(closeTo(arrow.getPosition(), Vector3f(0.5f, 200.449997f, 20.4700003f)),
                "second tick after the chunk loaded: " + describe(arrow.getPosition()));
        owner.removeActor(id);
    }

    // an arrow that would reach a wall just before the edge waits rather than fly on: nothing is passed through,
    // and it plants in the wall once the chunk beyond is loaded again
    void wallBeforeTheEdge(ServerNetworkHandler &owner, Level &level) {
        const BlockState stone = VanillaBlocks::fromIdentifier("minecraft:stone")->toBlockState();
        for (int32_t y = 195; y <= 205; ++y) {
            for (int32_t x = 0; x < 16; ++x)
                level.setBlock(Vector3i(x, y, 31), stone, false);
        }
        ServerActor &arrow = launch(owner, level, "minecraft:arrow", Vector3f(0.5f, 200.5f, 26.5f),
                                    Vector3f(0.0f, 0.0f, 3.0f));
        const int64_t id = arrow.getUniqueId();
        owner.tickActors();
        require(closeTo(arrow.getPosition(), Vector3f(0.5f, 200.5f, 29.5f)),
                "the arrow did not fly to the wall's chunk edge: " + describe(arrow.getPosition()));
        for (int32_t tick = 0; tick < 5; ++tick)
            owner.tickActors();
        require(!level.isChunkResident(0, 2), "the arrow before the wall loaded chunk (0, 2)");
        require(!arrow.getProjectileData().mStuck && closeTo(arrow.getPosition(), Vector3f(0.5f, 200.5f, 29.5f)),
                "the arrow before the wall moved to " + describe(arrow.getPosition()));

        level.insertChunk(LevelChunk(0, 2));
        owner.tickActors();
        require(arrow.getProjectileData().mStuck, "the arrow did not plant in the wall once the chunk loaded, at "
                                                          + describe(arrow.getPosition()));
        require(arrow.getPosition().z <= 31.0f + TOLERANCE,
                "the arrow passed the wall to " + describe(arrow.getPosition()));
        owner.removeActor(id);
    }

    // a snowball left in a chunk not in memory: it is not ticked and does not load the chunk, but still expires
    void waitingInAnUnloadedChunk(ServerNetworkHandler &owner, Level &level) {
        ServerActor &snowball = launch(owner, level, "minecraft:snowball", Vector3f(0.5f, 200.5f, 0.5f),
                                       Vector3f(0.0f, 0.5f, 1.5f));
        const int64_t id = snowball.getUniqueId();
        snowball.setPosition(Vector3f(80.5f, 200.5f, 80.5f));
        require(!level.isChunkResident(5, 5), "chunk (5, 5) is in memory before the test");
        owner.tickActors();
        require(!level.isChunkResident(5, 5), "the snowball loaded chunk (5, 5)");
        require(closeTo(snowball.getPosition(), Vector3f(80.5f, 200.5f, 80.5f)),
                "the snowball in an unloaded chunk moved to " + describe(snowball.getPosition()));

        int32_t ticks = 1;
        while (owner.getActor(id) != nullptr && ticks < 1300) {
            owner.tickActors();
            ++ticks;
        }
        require(owner.getActor(id) == nullptr, "the waiting snowball never expired");
        require(ticks > 1150, "the waiting snowball expired early, after " + std::to_string(ticks) + " ticks");
        require(!level.isChunkResident(5, 5), "the snowball loaded chunk (5, 5) while it waited");
    }

    void run() {
        ServerNetworkHandler owner("Projectile unloaded chunk", "", 1);
        EntityDefinitions::initialize();
        Level &level = owner.getWorlds().getDefault().getOverworld();
        level.insertChunk(LevelChunk(0, 0));
        waitsAtTheEdge(owner, level);
        wallBeforeTheEdge(owner, level);
        waitingInAnUnloadedChunk(owner, level);
    }
}

int main() {
    const auto originalRoot = ServerPaths::getRoot();
    const auto directory = std::filesystem::temp_directory_path()
                           / ("falcon-projectile-unloaded-chunk-"
                              + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try {
        std::filesystem::create_directories(directory);
        ServerPaths::setRoot(directory);
        run();
    } catch (const std::exception &error) {
        std::clog << "Projectile unloaded chunk regression failed: " << error.what() << '\n';
        result = 1;
    }
    ServerPaths::setRoot(originalRoot);
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return result;
}
