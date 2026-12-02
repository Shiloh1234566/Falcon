#include "Network/ServerNetworkHandler.h"
#include "Scripting/Content/CustomContentRegistry.h"
#include "Server/ServerPaths.h"
#include "World/Actor/ActorAttributes.h"
#include "World/Actor/Player/ServerPlayer.h"
#include "World/Level/Chunk/LevelChunk.h"
#include "World/Level/Level.h"
#include "World/Level/World.h"
#include "World/Level/WorldManager.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

class ServerTickProbe {
public:
    static void advance(ServerNetworkHandler &owner, int64_t ticks) {
        owner.mCurrentTick += ticks;
    }
};

namespace {
    void require(bool condition, const std::string &message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    // a pack item with minecraft:use_modifiers and a use_duration, but no food or shooter, is held for its duration
    // like a goat horn, so itemStartUse / itemStopUse / itemCompleteUse reach scripts as they do on BDS
    void run() {
        ServerNetworkHandler owner("Pack hold use", "", 1);
        Level &level = owner.getWorlds().getDefault().getOverworld();
        level.insertChunk(LevelChunk(0, 0));

        CustomItemDefinition wand;
        wand.mIdentifier = "test:wand";
        wand.mDisplayName = "Wand";
        wand.mHasUseModifiers = true;
        wand.mUseDuration = 1.0f;
        require(CustomContentRegistry::getInstance().registerItem(wand, owner.getItemDefinitions()) != nullptr,
                "the wand item was refused");

        NetworkIdentifier id;
        ServerPlayer &player = owner.getPlayers().try_emplace(id, id, 3101).first->second;
        player.setName("Holder");
        player.getAttributes() = ActorAttributes::createPlayerDefaults();
        player.moveToLevel(level);
        player.setLoginState(ServerPlayer::LoginState::Spawned);
        player.setPosition(Vector3f(0.5f, 100.0f, 0.5f));
        player.getInventory().setItemInHand(owner.createItemStack("test:wand", 1));

        owner._useHeldItem(player);
        require(player.getFlags().get(ActorFlag::UsingItem), "the wand did not start a held use");
        ServerTickProbe::advance(owner, 19);
        owner._tickItemUse(player);
        require(player.getFlags().get(ActorFlag::UsingItem), "the wand's use ended before its use_duration");
        ServerTickProbe::advance(owner, 1);
        owner._tickItemUse(player);
        require(!player.getFlags().get(ActorFlag::UsingItem), "the wand's use outlived its use_duration");
        require(player.getInventory().getItemInHand().mCount == 1, "completing the held use consumed the wand");
    }
}

int main() {
    const auto originalRoot = ServerPaths::getRoot();
    const auto directory = std::filesystem::temp_directory_path()
                           / ("falcon-pack-hold-use-"
                              + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try {
        std::filesystem::create_directories(directory);
        ServerPaths::setRoot(directory);
        run();
        std::cout << "pack hold use checks passed\n";
    } catch (const std::exception &error) {
        std::cerr << "Pack hold use regression failed: " << error.what() << '\n';
        result = 1;
    }
    ServerPaths::setRoot(originalRoot);
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return result;
}
