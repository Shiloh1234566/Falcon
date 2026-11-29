#include "Network/ServerNetworkHandler.h"
#include "Server/ServerPaths.h"
#include "World/Level/Block/Actor/BlockActor.h"
#include "World/Level/Block/Actor/BlockActorStore.h"
#include "World/Level/Block/Actor/MobSpawnerBlockActor.h"
#include "World/Level/Block/BlockNames.h"
#include "World/Level/Chunk/LevelChunk.h"
#include "World/Level/Level.h"
#include "World/Level/World.h"
#include "World/Level/WorldManager.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
    // the store visits a block actor each tick until its first tick shows its type keeps the base tick, which does
    // nothing; a type with its own tick is visited every tick
    void require(bool condition, const std::string &message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    // a type with its own tick
    class CountingBlockActor : public BlockActor {
    public:
        explicit CountingBlockActor(int *ticks) : mTicks(ticks) {}

        const char *getBlockActorId() const override {
            return "TestCounting";
        }

        Tag saveNbt() const override {
            return Tag::ofCompound();
        }

        void loadNbt(const Tag &, const PacketCodecContext &) override {
        }

        bool tick(ServerNetworkHandler &) override {
            ++*mTicks;
            return true;
        }

    private:
        int *mTicks;
    };

    // counts its visits, then runs the base tick, as a type without its own tick does
    class IdleBlockActor : public CountingBlockActor {
    public:
        explicit IdleBlockActor(int *ticks) : CountingBlockActor(ticks) {}

        bool tick(ServerNetworkHandler &owner) override {
            CountingBlockActor::tick(owner);
            return BlockActor::tick(owner);
        }
    };

    template <typename T>
    void place(BlockActorStore &store, const Vector3i &position, int *ticks) {
        std::unique_ptr<T> actor(new T(ticks));
        actor->setPosition(position);
        store.insert(std::move(actor));
    }

    void ticking(ServerNetworkHandler &owner, Level &level) {
        BlockActorStore &store = level.getBlockActors();
        int counted = 0;
        int idle = 0;
        place<CountingBlockActor>(store, Vector3i(1, 64, 1), &counted);
        place<IdleBlockActor>(store, Vector3i(2, 64, 1), &idle);
        for (int tick = 0; tick < 10; ++tick)
            store.tick(owner);
        require(counted == 10, "a ticking block actor ran " + std::to_string(counted) + " of 10 ticks");
        require(idle == 1, "an idle block actor was visited " + std::to_string(idle) + " times, want once");
        require(store.find(Vector3i(2, 64, 1)) != nullptr, "the idle block actor left the store");

        // a ticking type placed where an idle one was is visited again
        int replaced = 0;
        place<CountingBlockActor>(store, Vector3i(2, 64, 1), &replaced);
        for (int tick = 0; tick < 5; ++tick)
            store.tick(owner);
        require(replaced == 5, "a ticking block actor in an idle one's place ran " + std::to_string(replaced)
                                       + " of 5 ticks");

        // one removed between ticks is not visited
        store.remove(Vector3i(1, 64, 1));
        const int before = counted;
        store.tick(owner);
        require(counted == before, "a removed block actor was still ticked");
        store.remove(Vector3i(2, 64, 1));
    }

    // a store moved into another, as a level reloads, keeps ticking what it held
    void moved(ServerNetworkHandler &owner, Level &level) {
        BlockActorStore loaded(level);
        int counted = 0;
        place<CountingBlockActor>(loaded, Vector3i(3, 64, 1), &counted);
        level.getBlockActors().moveStateFrom(std::move(loaded));
        for (int tick = 0; tick < 4; ++tick)
            level.getBlockActors().tick(owner);
        require(counted == 4, "a moved block actor ran " + std::to_string(counted) + " of 4 ticks");
        level.getBlockActors().remove(Vector3i(3, 64, 1));
    }

    // the spawner reads its block again only after its chunk changed: a block written past the level's block
    // setter still removes it on the next tick
    void spawnerBlockChange(ServerNetworkHandler &owner, Level &level) {
        const Vector3i position(4, 64, 4);
        level.setBlockState(position.x, position.y, position.z, BlockState(BlockNames::MOB_SPAWNER));
        MobSpawnerBlockActor &spawner = level.getBlockActors().getOrCreate<MobSpawnerBlockActor>(position);
        spawner.setEntityIdentifier("minecraft:zombie");
        for (int tick = 0; tick < 3; ++tick)
            level.getBlockActors().tick(owner);
        require(level.getBlockActors().find<MobSpawnerBlockActor>(position) != nullptr,
                "the spawner left with its block still there");

        level.getChunk(0, 0).setBlock(position.x & 15, position.y, position.z & 15, BlockState("minecraft:stone"));
        level.getBlockActors().tick(owner);
        require(level.getBlockActors().find(position) == nullptr, "the spawner stayed after its block was replaced");
    }

    void run() {
        ServerNetworkHandler owner("Block actor ticking", "", 1);
        Level &level = owner.getWorlds().getDefault().getOverworld();
        level.insertChunk(LevelChunk(0, 0));
        ticking(owner, level);
        moved(owner, level);
        spawnerBlockChange(owner, level);
    }
}

int main() {
    const auto originalRoot = ServerPaths::getRoot();
    const auto directory = std::filesystem::temp_directory_path()
                           / ("falcon-block-actor-ticking-"
                              + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try {
        std::filesystem::create_directories(directory);
        ServerPaths::setRoot(directory);
        run();
    } catch (const std::exception &error) {
        std::clog << "Block actor ticking regression failed: " << error.what() << '\n';
        result = 1;
    }
    ServerPaths::setRoot(originalRoot);
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return result;
}
