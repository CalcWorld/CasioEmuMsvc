#include "UpdateChecker.h"
#include "Config.hpp"
#include "../../third_party/nlohmann/json.hpp"
#ifndef __ANDROID__
#include <curl/curl.h>
#else
#include "Platform/AndroidPlatform.hpp"
#endif
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <cstdio>

namespace casioemu {
namespace {

constexpr const char* kApi = "https://api.github.com/repos/telecomadm1145/CasioEmuMsvc/releases?per_page=1";
constexpr const char* kReleaseBase = "https://github.com/telecomadm1145/CasioEmuMsvc/releases/tag/";
constexpr const char* kCachePath = "update-check.json";
constexpr auto kCacheLifetime = std::chrono::hours(1);
std::string updateDiagnostic(const std::exception& error) {
	if (auto* parse=dynamic_cast<const nlohmann::json::parse_error*>(&error))
		return "JSON parse error "+std::to_string(parse->id)+" at byte "+std::to_string(parse->byte);
	if (auto* json=dynamic_cast<const nlohmann::json::exception*>(&error))
		return "JSON error "+std::to_string(json->id);
	return error.what();
}
constexpr std::size_t kMaxResponseSize = 1024 * 1024;
size_t Write(void* p, size_t s, size_t n, void* u) {
	const auto bytes = s * n; auto& body = *static_cast<std::string*>(u);
	if (bytes > kMaxResponseSize || body.size() > kMaxResponseSize - bytes) return 0;
	body.append(static_cast<char*>(p), bytes); return bytes;
}

bool SetTrustedReleaseUrl(UpdateInfo& release) {
	constexpr std::string_view prefix = "stable-";
	if (release.tag.size() < prefix.size() + 14 + 1 + 7 || release.tag.size() > prefix.size() + 14 + 1 + 40
		|| release.tag.compare(0, prefix.size(), prefix) != 0) return false;
	const std::size_t timestamp_begin = prefix.size();
	const std::size_t separator = timestamp_begin + 14;
	for (std::size_t i = timestamp_begin; i < separator; ++i)
		if (release.tag[i] < '0' || release.tag[i] > '9') return false;
	if (release.tag[separator] != '-') return false;
	for (std::size_t i = separator + 1; i < release.tag.size(); ++i) {
		const char ch = release.tag[i];
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
	}
	release.url = std::string(kReleaseBase) + release.tag;
	return true;
}

UpdateInfo EvaluateRelease(UpdateInfo release) {
	logger::Debug("Update","Local commit=%s ref=%s remote tag=%s",GIT_COMMIT_HASH,GIT_LATEST_TAG,release.tag.c_str());
	if (release.tag.empty() || release.tag == GIT_LATEST_TAG || release.tag.find(GIT_COMMIT_HASH) != std::string::npos) {
		logger::Debug("Update","No update available");
		return {};
	}
	logger::Info("Update","Update available: %s (%s)",release.tag.c_str(),release.url.c_str());
	return release;
}

std::string LocalDate();

std::optional<UpdateInfo> LoadCachedRelease(std::chrono::steady_clock::duration& validFor) {
	std::ifstream input{kCachePath, std::ios::binary};
	if (!input) return std::nullopt;
	try {
		const auto cache = nlohmann::json::parse(input);
		const auto checked_at = cache.value("checked_at", std::int64_t{});
		const auto now = std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
		if (checked_at <= 0 || now < checked_at || now - checked_at >= std::chrono::duration_cast<std::chrono::seconds>(kCacheLifetime).count()) {
			logger::Debug("Update","Cached result expired");
			return std::nullopt;
		}
		UpdateInfo release{cache.value("tag", ""), {}, cache.value("title", ""), cache.value("notes", "")};
		if (!SetTrustedReleaseUrl(release)) {
			logger::Debug("Update","Ignoring cache with invalid release tag");
			return std::nullopt;
		}
		logger::Debug("Update","Using cached release result: %s",release.tag.c_str());
		validFor=kCacheLifetime-std::chrono::seconds(now-checked_at);

		return release;
	}
	catch (const std::exception& e) {
		logger::Warn("Update","Ignoring invalid cache: %s",updateDiagnostic(e).c_str());
		return std::nullopt;
	}
}

void SaveCachedRelease(const UpdateInfo& release) {
	try {
		const auto checked_at = std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
		nlohmann::json cache{{"checked_at", checked_at}, {"tag", release.tag},
			{"title", release.title}, {"notes", release.notes}};
		try {
			std::ifstream prior{kCachePath,std::ios::binary};
			const auto old=nlohmann::json::parse(prior);
			cache["dismissed_tag"]=old.value("dismissed_tag","");
			cache["dismissed_on"]=old.value("dismissed_on","");
		} catch (...) {}
		std::ofstream output{kCachePath, std::ios::binary | std::ios::trunc};
		if (!output) throw std::runtime_error("cannot open cache file");
		output << cache.dump();
		if (!output) throw std::runtime_error("cannot write cache file");
		logger::Debug("Update","Cached release result for 1 hour");
	}
	catch (const std::exception& e) {
		logger::Warn("Update","Failed to save cache: %s",updateDiagnostic(e).c_str());
	}
}

std::string LocalDate() {
	const std::time_t now = std::time(nullptr);
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &now);
#else
	localtime_r(&now, &local);
#endif
	char value[11]{};
	std::strftime(value, sizeof(value), "%Y-%m-%d", &local);
	return value;
}

bool DismissedToday(const std::string& tag) {
	std::ifstream input{kCachePath, std::ios::binary};
	if(!input)return false;
	try {
		const auto cache=nlohmann::json::parse(input);
		return cache.value("dismissed_tag","")==tag && cache.value("dismissed_on","")==LocalDate();
	} catch (...) {return false;}
}

void SaveDismissal(const std::string& tag) {
	try {
		std::ifstream input{kCachePath, std::ios::binary};
		if (!input) throw std::runtime_error("cache file does not exist");
		auto cache = nlohmann::json::parse(input);
		cache["dismissed_tag"] = tag;
		cache["dismissed_on"] = LocalDate();
		std::ofstream output{kCachePath, std::ios::binary | std::ios::trunc};
		if (!output) throw std::runtime_error("cannot open cache file");
		output << cache.dump();
		if (!output) throw std::runtime_error("cannot write cache file");
		logger::Info("Update","Suppressed %s for today",tag.c_str());
	}
	catch (const std::exception& e) {
		logger::Warn("Update","Failed to save dismissal: %s",updateDiagnostic(e).c_str());
	}
}

UpdateInfo Check(std::chrono::steady_clock::duration& validFor) {
	if (auto cached = LoadCachedRelease(validFor)) return EvaluateRelease(std::move(*cached));
	std::string body;
	const char* api = kApi;
	logger::Debug("Update","Checking releases: %s",api);
#ifdef __ANDROID__
	auto* env = android::Env();
	if (!env) throw std::runtime_error("Android runtime unavailable");
	jclass cls = android::GameClass(env);
	if (!cls) throw std::runtime_error("Android update API unavailable");
	jmethodID method = env->GetStaticMethodID(cls, "checkUpdate", "(Ljava/lang/String;)[B");
	if (!method) throw std::runtime_error("Android update API unavailable");
	jstring url = env->NewStringUTF(api); auto bytes = static_cast<jbyteArray>(env->CallStaticObjectMethod(cls, method, url));
	env->DeleteLocalRef(url); env->DeleteLocalRef(cls);
	if (env->ExceptionCheck()) { env->ExceptionClear(); throw std::runtime_error("release request failed"); }
	if (!bytes) throw std::runtime_error("release request failed");
	const jsize len = env->GetArrayLength(bytes); body.assign(static_cast<size_t>(len), '\0');
	env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(body.data())); env->DeleteLocalRef(bytes);
#else
	CURL* c = curl_easy_init(); if (!c) throw std::runtime_error("curl init failed");
	curl_slist* h = nullptr;
	h = curl_slist_append(h, "Accept: application/vnd.github+json");
	h = curl_slist_append(h, "User-Agent: CasioEmuMsvc-update-checker");
	curl_easy_setopt(c, CURLOPT_URL, api); curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L); curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 10000L); curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, Write); curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	const auto code = curl_easy_perform(c); long status = 0; curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
	logger::Debug("Update","HTTP result: curl=%d status=%ld bytes=%zu", static_cast<int>(code), status, body.size());
	curl_slist_free_all(h); curl_easy_cleanup(c); if (code != CURLE_OK || status < 200 || status >= 300) throw std::runtime_error("release request failed");

#endif
	const auto releases = nlohmann::json::parse(body); if (!releases.is_array() || releases.empty()) { logger::Debug("Update","No releases returned"); return {}; }
	const auto& json = releases.front();
	const auto string_value = [&json](const char* name) {
		const auto it = json.find(name);
		return it != json.end() && it->is_string() ? it->get<std::string>() : std::string{};
	};
	UpdateInfo release{string_value("tag_name"), {}, string_value("name"), string_value("body")};
	if (!SetTrustedReleaseUrl(release)) {
		logger::Warn("Update","Ignoring release with invalid tag: %s",release.tag.c_str());
		return {};
	}
	SaveCachedRelease(release);
	return EvaluateRelease(std::move(release));
}
}
UpdateChecker::UpdateChecker() : state_(std::make_shared<State>()) {}
UpdateChecker::~UpdateChecker() = default;
void UpdateChecker::Start() {
	auto state = state_;
	{
		std::lock_guard lock(state->mutex);
		const auto now=std::chrono::steady_clock::now();
		if(started_ && (!state->ready || now-state->startedAt<state->validFor))return;
		started_=true;
		state->startedAt=now;
		state->ready=false;
	}
	std::thread([state]() {
		UpdateInfo result;
		std::chrono::steady_clock::duration validFor=kCacheLifetime;
		try { result = Check(validFor); }
		catch (const std::exception& e) { logger::Warn("Update","Check failed: %s",updateDiagnostic(e).c_str()); }
		catch (...) { logger::Debug("Update","Check failed: unknown error"); }
		{ std::lock_guard lock(state->mutex); state->result = std::move(result); state->validFor=validFor; }
		state->ready.store(true, std::memory_order_release);
	}).detach();
}
bool UpdateChecker::Ready() const { return state_->ready.load(std::memory_order_acquire); }
UpdateInfo UpdateChecker::TakeResult(bool honorDesktopDismissal) {
	std::lock_guard lock(state_->mutex);
	if(honorDesktopDismissal && !state_->result.tag.empty() && DismissedToday(state_->result.tag))return {};
	return state_->result;
}
void UpdateChecker::DismissForToday(const std::string& tag) const { SaveDismissal(tag); }
}
