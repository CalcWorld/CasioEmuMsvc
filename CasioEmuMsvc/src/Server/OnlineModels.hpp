#pragma once
#include "InstanceManager.hpp"
#ifndef __ANDROID__
#include "StartupUi/OnlineLoopbackServer.h"
#endif
#include <charconv>
#include <fstream>

namespace casioemu::server {
// Serialize provider transactions as before; cached catalogue reads do not wait for I/O.
class OnlineModels {
	Catalog& catalog;
	InstanceManager& instances;
	const std::string localHost;
	std::mutex onlineMutex;
	std::unique_ptr<OnlineModelClient> onlineClient;
	std::string onlineToken, onlineState;
	std::string provider;
	bool sessionOnly=false;
	std::chrono::steady_clock::time_point onlineExpiry{};
    const bool desktop;
#ifndef __ANDROID__
    std::unique_ptr<casioemu::OnlineLoopbackServer> callback;
#endif
    std::string verificationUrl, authorization;
    std::atomic<bool> approvalStop=false;
    std::thread approvalWorker; // Joined before destroying callback or session state.

    void cancelDesktopLocked() {
#ifndef __ANDROID__
        callback.reset();
#endif
        verificationUrl.clear();
        authorization.clear();
    }
    void finish(const std::string& grant) {
        try {
            onlineClient->PollAuthorization(grant,onlineToken);
            sessionOnly=!OnlineTokenPersistenceAvailable();
            if (!sessionOnly) {
                try { SaveOnlineToken(onlineClient->ApiBase(),onlineToken); }
                catch (const std::exception&) { sessionOnly=true; }
            }
        } catch(const std::exception&) { throw ServiceError(Failure::unauthorized,"approval-failed"); }
    }
    void watchCallback() {
        while (!approvalStop.load()) {
            std::this_thread::sleep_for(150ms);
            std::lock_guard lock(onlineMutex);
            if (approvalStop.load() || authorization!="pending") continue;
            if (std::chrono::steady_clock::now()>onlineExpiry) {
                cancelDesktopLocked();
                authorization="expired";
#ifndef __ANDROID__
            } else if (callback && callback->Completed()) {
                auto grant=callback->ApprovalGrant();
                cancelDesktopLocked();
                try { finish(grant); }
                catch (const ServiceError&) { authorization="failed"; }
            } else if (callback && !callback->Error().empty()) {
                cancelDesktopLocked();
                authorization="failed";
#endif
            }
        }
    }

	static std::string savedProvider() {
		std::ifstream settings{"online_api.cfg"};
		std::string value;
		if (std::getline(settings,value) && value.size()<512) {
			if (!value.empty() && value.back()=='\r') value.pop_back();
			return value;
		}
		return std::string();
	}
	static bool validProvider(std::string_view value) {
		const bool secure=value.starts_with("https://");
		if (value.size()>=512 || (!secure && !value.starts_with("http://127.0.0.1:"))
			|| value.find_first_of("?#@ ")!=std::string_view::npos || value.find(char(92))!=std::string_view::npos
			|| std::any_of(value.begin(),value.end(),[](unsigned char c){return c<32 || c==127;})) return false;
		const auto afterScheme=value.substr(secure?8:7);
		const auto authority=afterScheme.substr(0,afterScheme.find('/'));
		if(authority.empty() || authority.front()==':') return false;
		const auto hostEnd=authority.front()=='['?authority.find(']'):authority.find(':');
		if (authority.front()=='[' && (hostEnd==std::string_view::npos || hostEnd<2)) return false;
		const auto portAt=authority.front()=='['?hostEnd+1:hostEnd;
		if (portAt!=std::string_view::npos && portAt<authority.size()) {
			if(authority[portAt]!=':') return false;
			const auto digits=authority.substr(portAt+1);
			unsigned int port{};
			const auto result=std::from_chars(digits.data(),digits.data()+digits.size(),port);
			if (result.ec!=std::errc{} || result.ptr!=digits.data()+digits.size() || port==0 || port>65535) return false;
		}
		return true;
	}
	void loadOnlineModels() {
		auto models=onlineClient->ListModels(onlineToken);
		std::set<std::string> seen;
		std::lock_guard lock(catalog.mutex);
		catalog.onlineModels.clear();
		for (auto& model:models)
			if (seen.insert(model.id).second) catalog.onlineModels.push_back(std::move(model));
	}
	void restoreLogin() {
		if (!validProvider(provider)) return;
		try {
			auto client=std::make_unique<OnlineModelClient>(provider);
			auto token=LoadOnlineToken(client->ApiBase());
			if (!token.empty()) {
				onlineClient=std::move(client);
				onlineToken=std::move(token);
			}
		} catch (const std::exception&) {
			// A missing or inaccessible credential store must not block startup.
		}
	}
	void forgetLogin() {
        cancelDesktopLocked();
		if (onlineClient) ClearOnlineToken(onlineClient->ApiBase());
		catalog.clearOnline();
		onlineToken.clear();
		onlineState.clear();
		onlineClient.reset();
		sessionOnly=false;
	}

	void changeAddress(const std::string& address) {
		if (!onlineToken.empty()) throw ServiceError(Failure::conflict,"already-signed-in");
		if (!address.empty() && !validProvider(address)) throw ServiceError(Failure::invalid,"invalid-address");
		std::ofstream settings{"online_api.cfg",std::ios::trunc};
		if (!settings) throw ServiceError(Failure::internal,"settings-write-failed");
		settings<<address;
		settings.close();
		if (!settings) throw ServiceError(Failure::internal,"settings-write-failed");
		onlineState.clear();
        cancelDesktopLocked();
		onlineClient.reset();
		provider=address;
		restoreLogin();
	}

	Json login() {
		if (!onlineToken.empty()) throw ServiceError(Failure::conflict,"already-signed-in");
		if (!validProvider(provider)) throw ServiceError(Failure::invalid,"invalid-address");
		onlineClient=std::make_unique<OnlineModelClient>(provider);
		ClearOnlineToken(onlineClient->ApiBase());
        std::string redirect;
#ifndef __ANDROID__
        std::unique_ptr<casioemu::OnlineLoopbackServer> temporary;
#endif
        if (desktop) {
            cancelDesktopLocked();
#ifdef __ANDROID__
            redirect="u8emu://online-auth";
#else
            temporary=std::make_unique<casioemu::OnlineLoopbackServer>();
            redirect=temporary->RedirectUri();
#endif
        } else {
            std::random_device r;
            onlineState.clear();
            for (int i=0;i<5;++i) onlineState+=std::to_string(r());
            redirect="http://"+localHost+"/online-approval/"+onlineState;
        }
        onlineExpiry=std::chrono::steady_clock::now()+10min;
        auto auth=onlineClient->StartAuthorization(redirect);
        if (!(auth.verification_uri.starts_with("https://") ||
            auth.verification_uri.starts_with("http://127.0.0.1:"))) throw std::runtime_error("Unsafe approval URL");
        if (desktop) {
            verificationUrl=auth.verification_uri;
#ifndef __ANDROID__
            callback=std::move(temporary);
#endif
            authorization="pending";
        }
		return {{"verificationUrl",auth.verification_uri}};
	}

	Json launch(const std::string& modelId) {
		if (modelId.size()>80 || modelId.empty() || modelId.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=std::string::npos) throw ServiceError(Failure::invalid,"invalid-model-id");
		for (const auto& item:catalog.onlineList()) {
			if (item.at("state")=="off") continue;
			if (item.at("id")==modelId) {
				if (item.at("state")=="running") return item;
				throw ServiceError(Failure::conflict,"instance-busy");
			}
		}
		instances.slots.check(); // Avoid downloading when full. Worker creation checks again.
		auto findModel=[&] {
			return std::find_if(catalog.onlineModels.begin(),catalog.onlineModels.end(),
				[&](const auto& m){return m.id==modelId;});
		};
		if (findModel()==catalog.onlineModels.end()) loadOnlineModels();
		auto model=findModel();
		if (model==catalog.onlineModels.end()) throw ServiceError(Failure::missing,"not-found");
		struct Download {
			Catalog& catalog;
			~Download() {std::lock_guard lock(catalog.mutex);catalog.downloading.clear();}
		} download{catalog};
		{std::lock_guard lock(catalog.mutex);catalog.downloading=modelId;}
		auto archive=onlineClient->DownloadModel(onlineToken,modelId);
		const auto id=catalog.addOnline(*model,archive);
		instances.launchOnline(id);
		for (const auto& item:catalog.onlineList())
			if (item.at("instanceId")==id && item.at("state")=="running") return item;
		throw ServiceError(Failure::conflict,"instance-busy");
	}

public:
	OnlineModels(InstanceManager& manager, std::string host,bool native)
		: catalog(manager.catalog), instances(manager), localHost(std::move(host)), provider(savedProvider()), desktop(native) {
		restoreLogin();
        if (desktop) approvalWorker=std::thread([this]{watchCallback();});
	}

    ~OnlineModels() {
        approvalStop=true;
        if(approvalWorker.joinable())approvalWorker.join();
    }

    void cancelDesktop() {
        std::lock_guard lock(onlineMutex);
        cancelDesktopLocked();
    }

    bool canOpenVerification(std::string_view url) {
        std::lock_guard lock(onlineMutex);
#ifdef __ANDROID__
        return authorization=="pending" && verificationUrl==url;
#else
        return callback && verificationUrl==url;
#endif
    }

#ifdef __ANDROID__
    // Only the trusted Activity's existing deep link can reach this entry.
    // The provider still validates the grant through PollAuthorization.
    void completeAndroid(const std::string& grant) {
        std::lock_guard lock(onlineMutex);
        if (!desktop || !onlineClient || authorization!="pending") return;
        if (std::chrono::steady_clock::now()>onlineExpiry) {
            cancelDesktopLocked(); authorization="expired";return;
        }
        cancelDesktopLocked();
        try { finish(grant); }
        catch (const ServiceError&) { authorization="failed"; }
    }
#endif

    Json status() {
		std::lock_guard lock(onlineMutex);
        Json result={{"address",provider},{"signedIn",!onlineToken.empty()},{"sessionOnly",sessionOnly}};
        if (desktop) result["authorization"]=authorization;
        return result;
	}

	Json list() { return {{"models",catalog.onlineList()}}; }

	Json command(const std::string& op,const std::string& body) {
		std::lock_guard lock(onlineMutex);
		try {
			if (op=="address") { changeAddress(body); return nullptr; }
			if (op=="login") return login();
			if (op=="logout") {
				if (onlineClient && !onlineToken.empty()) {
					try { onlineClient->RevokeDevice(onlineToken); }
					catch (const std::exception&) { /* Always finish local logout. */ }
				}
				forgetLogin();
				return nullptr;
			}
			if (!onlineClient || onlineToken.empty()) throw ServiceError(Failure::unauthorized,"sign-in-required");
			if (op=="refresh") { loadOnlineModels(); return list(); }
			if (op=="launch") return launch(body);
			throw ServiceError(Failure::missing,"not-found");
		} catch (const OnlineAuthenticationError&) {
			forgetLogin();
			throw ServiceError(Failure::unauthorized,"expired");
		} catch (const ServiceError&) { throw; }
		catch (const std::exception&) { throw ServiceError(Failure::upstream,"provider-failed"); }
	}

	void approve(const std::string& state,const std::string& grant) {
		std::lock_guard lock(onlineMutex);
		if (!onlineClient || onlineState!=state || std::chrono::steady_clock::now()>onlineExpiry)
			throw ServiceError(Failure::invalid,"invalid-approval");
		onlineState.clear();
		finish(grant);
	}
};
}
