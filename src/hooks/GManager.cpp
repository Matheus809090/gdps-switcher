#include "GManager.hpp"
#include "../utils/GDPSMain.hpp"

#ifdef GEODE_IS_IOS
    static constexpr const char* const gdpsesPath = "save/gdpses";
#else
    static constexpr const char* const gdpsesPath = "gdpses";
#endif

std::vector<GSGManager*> GSGManager::Fields::m_managers = {};

static bool ensureServerDirectory(const asp::fs::Path& dir, GDPSMain* main) {
    auto result = geode::utils::file::createDirectoryAll(dir);
    if (!result) {
        const auto error = result.unwrapErr().toString();
        main->registerIssue(fmt::format("Failed to create server save directory: {}", error));
        log::error("Failed to create directory '{}': {}", dir.string(), error);
        return false;
    }
    return true;
}

void GSGManager::setup() {
    if (getUserObject("DONT_CHANGE_DIR"_spr)) return GManager::setup();
    const auto main = GDPSMain::get();
    if (!main->isActive()) return GManager::setup();
    if (m_fields->m_originalFileName != "") return GManager::setup();

    m_fields->m_originalFileName = m_fileName;
    GSGManager::Fields::m_managers.push_back(this);

    auto server = main->m_servers[main->m_currentServer];
    const auto dir = geode::dirs::getSaveDir() / "gdpses" / server->saveDir;

    if (!ensureServerDirectory(dir, main)) return;

    m_fileName = fmt::format("{}/{}/{}", gdpsesPath, server->saveDir, m_fileName);
    GManager::setup();
}

bool GSGManager::save(bool async) {
    if (GDPSMain::get()->shouldSaveGameData()) return GManager::save(async);
    return false;
}

void GSGManager::updateFileNames() {
    log::debug("Updating filenames");
    for (auto manager : Fields::m_managers) {
        if (!manager) continue;
        const auto main = GDPSMain::get();
        auto res = main->getCurrentServer();
        if (!res) {
            log::error("{}", res.unwrapErr());
            continue;
        }
        auto server = res.unwrap();
        const auto dir = geode::dirs::getSaveDir() / "gdpses" / server->saveDir;
        if (!ensureServerDirectory(dir, main)) continue;

        if (main->isActive()) {
            manager->m_fileName = fmt::format("{}/{}/{}", gdpsesPath, server->saveDir, manager->m_fields->m_originalFileName);
        }
    }
}
