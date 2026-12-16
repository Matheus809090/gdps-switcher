#include "GDPSMain.hpp"
#include "Types.hpp"

#include <Geode/Geode.hpp>
#include "ServerInfoManager.hpp"
#include "../hooks/GManager.hpp"
#include <regex>
#include <filesystem>

using namespace geode::prelude;

namespace {
    std::filesystem::path toStdPath(const asp::fs::Path& path) {
        return std::filesystem::path(path.string());
    }

    bool isInsideDirectory(const std::filesystem::path& directory, const std::filesystem::path& candidate) {
        const auto relative = candidate.lexically_normal().lexically_relative(directory.lexically_normal());
        if (relative.empty() || relative.is_absolute() || relative == ".") return false;
        const auto first = relative.begin();
        return first != relative.end() && *first != "..";
    }
}

GDPSMain* GDPSMain::m_instance = nullptr;

bool GDPSMain::isActive() const {
    if (!m_issues.empty())
        return false;
    if (isBase())
        return false;
    return true;
}

void GDPSMain::registerIssue(const std::string& issue) {
    m_issues.push_back(issue);
}

std::vector<std::string> GDPSMain::getIssues() {
    return m_issues;
}

void GDPSMain::save() const {
    // Due to Geode wanting to save Server objects themselves and us wanting to store
    // shared pointers, we have to copy into a new map because I can't be fucked to figure
    // out a way that avoids copying right now. TODO: Make ts better later
    std::map<int, GDPSTypes::Server> servers;
    for (const auto& [id, server] : m_servers) {
        if (id == ServerID::RobTop || id == ServerID::None)
            continue;
        servers[id] = *server.get();
    };

    Mod::get()->setSavedValue<std::map<int, GDPSTypes::Server>>("servers", servers);
}

[[nodiscard]] geode::Result<> GDPSMain::setServerSaveDir(std::shared_ptr<GDPSTypes::Server> server, std::string_view saveDir) {
    if (saveDir.empty()) {
        return geode::Err("Cannot make save directory empty.");
    }

    if (server->saveDir == saveDir) {
        log::warn("Attempted to set server save directory to itself.");
        return geode::Ok();
    }

    const auto gdpsesDir = toStdPath(Mod::get()->getSaveDir()) / "gdpses";
    const auto newSaveDirPath = (gdpsesDir / std::string(saveDir)).lexically_normal();
    const auto oldSaveDirPath = gdpsesDir / server->saveDir;

    if (!isInsideDirectory(gdpsesDir, newSaveDirPath)) {
        return geode::Err("Save directory must stay inside the GDPS save directory.");
    }

    std::error_code err;
    const bool newDirExists = std::filesystem::exists(newSaveDirPath, err);
    if (err) {
        return geode::Err("Error checking save directory {}: {}", newSaveDirPath.string(), err.message());
    }
    if (newDirExists) {
        return geode::Err("Save directory {} already exists!", newSaveDirPath.string());
    }

    std::filesystem::create_directories(newSaveDirPath.parent_path(), err);
    if (err) {
        return geode::Err("Error creating parent directory for {}: {}", newSaveDirPath.string(), err.message());
    }

    std::filesystem::rename(oldSaveDirPath, newSaveDirPath, err);
    if (err) {
        return geode::Err("Error moving save directory: {}", err.message());
    }
    server->saveDir = std::string(saveDir);

    return geode::Ok();
}

// I have a nagging feeling in my head making this return a shared_ptr could
// cause a memory leak, this may need to be changed later.
geode::Result<std::shared_ptr<GDPSTypes::Server>> GDPSMain::getCurrentServer() {
    // If this ever happens I will kill myself.
    if (!m_servers.contains(m_currentServer)) {
        return geode::Err("Current server not found");
    }
    return geode::Ok(m_servers[m_currentServer]);
}

geode::Result<std::shared_ptr<GDPSTypes::Server>> GDPSMain::getServer(int id) {
    if (!m_servers.contains(id)) {
        return geode::Err("Server at {} not found");
    }
    return geode::Ok(m_servers[id]);
}

geode::Result<> GDPSMain::setServerInfo(int id, std::string_view name, std::string_view url, std::string_view saveDir) {
    auto it = m_servers.find(id);
    if (it == m_servers.end()) {
        return geode::Err("Server not found.");
    }

    bool shouldRestore = m_shouldSaveGameData;
    m_shouldSaveGameData = false;
    auto& server = it->second;

    auto res = setServerSaveDir(server, saveDir); // This function handles empty strings for us.
    if (!res) {
        return geode::Err(res.unwrapErr());
    }

    if (!name.empty()) {
        server->name = name;
    }

    if (!url.empty()) {
        server->url = url;
    }

    if (m_currentServer == id) {
        ServerAPIEvents::updateServer(m_serverApiId, server->url);
        GSGManager::updateFileNames();
    }

    server->infoLoaded = false; // To force the fetch to work after we change the URL.
    ServerInfoManager::get()->fetch(server);
    m_shouldSaveGameData = shouldRestore;
    this->save();
    return geode::Ok();
}

geode::Result<> GDPSMain::registerServer(std::shared_ptr<GDPSTypes::Server> server) {
    if (m_servers.contains(server->id)) {
        return geode::Err("Server registery already contains this ID.\nContact developers for help.");
    }

    if (server->saveDir.empty()) {
        server->saveDir = fmt::format("{}", server->id);
    }

    m_servers[server->id] = server;
    ServerInfoManager::get()->fetch(server);
    return geode::Ok();
}

geode::Result<> GDPSMain::modifyRegisteredServer(const GDPSTypes::Server& server) {
    if (!m_servers.contains(server.id)) {
        return geode::Err("Server with this ID does not exist.\nContact developers for help.");
    }
    
    auto newSaveDir = server.saveDir;
    if (server.saveDir.empty()) {
        newSaveDir = fmt::format("{}", server.id);
    }

    if (newSaveDir != m_servers[server.id]->saveDir) {
        const auto gdpsesDir = toStdPath(geode::dirs::getSaveDir()) / "gdpses";
        const auto path = (gdpsesDir / newSaveDir).lexically_normal();
        if (!isInsideDirectory(gdpsesDir, path)) {
            return geode::Err("Save directory must stay inside the GDPS save directory.");
        }

        std::error_code errCode;
        const bool pathExists = std::filesystem::exists(path, errCode);
        if (errCode) {
            return geode::Err("Error checking validity of save directory: {}", errCode.message());
        }
        if (pathExists) {
            return geode::Err("Save directory \"{}\" already exists!", path.string());
        }

        const auto oldPath = gdpsesDir / m_servers[server.id]->saveDir;
        std::filesystem::create_directories(path.parent_path(), errCode);
        if (errCode) {
            return geode::Err("Error creating parent directory: {}", errCode.message());
        }
        std::filesystem::rename(oldPath, path, errCode);
        if (errCode) {
            return geode::Err("Error moving save directory: {}", errCode.message());
        }
    }

    bool infoLoaded = (server.url == m_servers[server.id]->url);

    m_servers[server.id]->name = server.name;
    m_servers[server.id]->url = server.url;
    m_servers[server.id]->saveDir = newSaveDir;
    m_servers[server.id]->infoLoaded = infoLoaded;

    if (m_currentServer == server.id) {
        ServerAPIEvents::updateServer(m_serverApiId, server.url);
        GSGManager::updateFileNames();
    }

    ServerInfoManager::get()->fetch(m_servers[server.id]);
    return geode::Ok();
}

geode::Result<> GDPSMain::deleteServer(std::shared_ptr<GDPSTypes::Server> server) {
    if (server->id == m_currentServer) {
        return geode::Err("Attempting to delete server currently in use.");
    }

    const auto gdpsesDir = toStdPath(geode::dirs::getSaveDir()) / "gdpses";
    const auto serverPath = gdpsesDir / server->saveDir;
    std::error_code err;

    if (!std::filesystem::exists(serverPath, err)) {
        if (err) {
            return geode::Err("Failed to check existence of path: {}\\n\\nfilesystem error: {}", serverPath.string(), err.message());
        }
        return geode::Err("Save directory does not exist: {}", serverPath.string());
    }

    const auto canonicalRoot = std::filesystem::weakly_canonical(gdpsesDir, err);
    if (err) {
        return geode::Err("Failed to resolve GDPS save directory: {}", err.message());
    }
    const auto canonicalServerPath = std::filesystem::canonical(serverPath, err);
    if (err) {
        return geode::Err("Failed to resolve save directory {}: {}", serverPath.string(), err.message());
    }

    if (!isInsideDirectory(canonicalRoot, canonicalServerPath)) {
        return geode::Err(
            "Attempted to delete a path outside the GDPS save directory: {}\\n\\n"
            "To prevent unintentional data loss, only saves inside {} can be deleted.",
            canonicalServerPath.string(), canonicalRoot.string()
        );
    }

    log::debug("Deleting {}", canonicalServerPath.string());
    std::filesystem::remove_all(canonicalServerPath, err);
    if (err) {
        return geode::Err("Failed to delete save data for {}: {}", server->name, err.message());
    }

    m_servers.erase(server->id);
    this->save();
    return geode::Ok();
}

geode::Result<> GDPSMain::deleteServer(int id) {
    auto it = m_servers.find(id);
    if (it == m_servers.end()) {
        return geode::Err("Server does not exist!");
    }
    return deleteServer(it->second);
}

geode::Result<> GDPSMain::switchServer(int id) {
    if (!serverExists(id)) {
        return geode::Err("Server does not exist!");
    }

    m_currentServer = id;
    return geode::Ok();
}

GDPSTypes::ServerInvalidity GDPSMain::isValidServer(const GDPSTypes::Server& server) const {
    using namespace GDPSTypes;
    ServerInvalidity validity = ServerInvalidity::Valid;
    // Regex is scary!
    static std::basic_regex urlRegex = std::regex("(http|https):\\/\\/([\\w_-]+(?:(?:\\.[\\w_-]+)+))([\\w.,@?^=%&:\\/~+#-]*[\\w@?^=%&\\/~+#-])");

    if (server.name.empty())
        validity |= ServerInvalidity::NameEmpty;
    if (server.url.empty())
        validity |= ServerInvalidity::UrlEmpty;
    else if (!std::regex_match(server.url, urlRegex))
        validity |= ServerInvalidity::UrlInvalid;

    return validity;
}

bool GDPSMain::serverExists(int id) const {
    return m_servers.find(id) != m_servers.end();
}

void GDPSMain::init() {
    for (const auto& [id, server] : 
        Mod::get()->getSavedValue<std::map<int, GDPSTypes::Server>>("servers")
    ) {
        m_servers[id] = std::make_shared<GDPSTypes::Server>(server);
    }
    m_currentServer =
        Mod::get()->getSavedValue<int>("current", -2);

    auto base = GDPSTypes::Server{-2, "Built-in Servers", ServerAPIEvents::getBaseUrl(), ".."};
    base.iconIsSprite = true;
    base.icon = "gdlogo.png"_spr;
    base.motd = "Vanilla Geometry Dash servers.";
    // ReSharper disable once CppDFAArrayIndexOutOfBounds
    m_servers[-2] = std::make_shared<GDPSTypes::Server>(base);
    const auto &server = m_servers[m_currentServer];
    if (m_currentServer >= 0 && isActive()) {
        log::info("Loading into GDPS: {}", server->url);
        m_serverApiId = ServerAPIEvents::registerServer(server->url, -40).id;
    }

    m_ServerAPIUpdateListener = ServerUpdatingEvent().listen([this](const Mod* updater, const std::string& url) -> geode::ListenerResult {
        if (url != m_servers[m_currentServer]->url) {
            m_shouldSaveGameData = false;
        } else {
            m_shouldSaveGameData = true;
        }
        return geode::ListenerResult::Propagate;
    });
}

GDPSMain* GDPSMain::get() {
    if (!m_instance) {
        m_instance = new GDPSMain;
        m_instance->init();
    }
    return m_instance;
}

bool GDPSMain::shouldSaveGameData() const {
    return m_shouldSaveGameData;
}

int GDPSMain::currentServer() const {
    return m_currentServer;
}

bool GDPSMain::isBase() const {
    return
        m_currentServer == -2;
}

bool GDPSMain::isBase(std::string url) {
    return 
        url == ServerAPIEvents::getBaseUrl()
    ||  fmt::format("{}/", url) == ServerAPIEvents::getBaseUrl();
}
