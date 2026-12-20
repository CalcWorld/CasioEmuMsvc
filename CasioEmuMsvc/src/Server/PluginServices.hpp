#pragma once
#include "Instance.hpp"
#include "../../../ServerPlugins/sdk/Plugin.h"

namespace casioemu::server::pluginServices {
inline Json snapshot(Instance& instance,const Json& args,const CE_Stream& io) {
	constexpr size_t chunk=128*1024;
	uint64_t id;
	{
		std::lock_guard lock(instance.mutex);
		id=++instance.nextChannel;
	}
	struct Transfer {
		Instance& instance;
		uint64_t id;
		~Transfer() {
			std::lock_guard lock(instance.mutex);
			instance.forward({wire::detach,id});
		}
	} transfer{instance,id};
	auto send=[&](const Json& command) {
		auto reply=instance.transact(command,id);
		if (reply.at(2)!="") throw std::runtime_error("Snapshot operation failed");
		return std::move(reply.at(6));
	};
	size_t size=0;
	if (args.at("import")) {
		size=args.at("size").get<size_t>();
		if (!size || size>128*1024*1024) throw std::invalid_argument("Invalid snapshot size");
		if (!io.read) throw std::invalid_argument("No snapshot source");
		for (size_t at=0;at<size;at+=chunk) {
			Bytes part(std::min(chunk,size-at));
			if (!io.read(io.context,part.data(),part.size())) throw std::runtime_error("Snapshot read failed");
			send({wire::debug,1,"tool","snapshotChunk",at,Json::binary(std::move(part))});
		}
		send({wire::debug,1,"tool","snapshotImport",size});
	} else {
		if (!io.write) throw std::invalid_argument("No snapshot destination");
		size=send({wire::debug,1,"tool","snapshotExport",args.at("id"),args.at("subtree")});
		for (size_t at=0;at<size;) {
			auto part=send({wire::debug,1,"tool","snapshotRead",at});
			auto& bytes=part.get_binary();
			if (bytes.empty()) throw std::runtime_error("Incomplete snapshot");
			if (!io.write(io.context,bytes.data(),bytes.size(),at)) throw std::runtime_error("Snapshot write failed");
			at+=bytes.size();
		}
	}
	return {{"size",size}};
}

inline Json keyboard(Instance& instance,const Json& args) {
	std::lock_guard lock(instance.mutex);
	if (instance.closing) throw std::runtime_error("Instance closing");
	auto& held=instance.pluginKeys;
	const auto op=args.at("op");
	if (op=="release") {
		while (!held.empty()) instance.key(held,*held.begin(),false);
	} else {
		int code=args.value("code",-1);
		if (args.contains("ki")) {
			const int ki=args.at("ki"),ko=args.at("ko");
			code=-1;
			for (int k:instance.validKeys) {
				const int col=instance.tiKeyboard?((k+7)&7):(k&15);
				int row=instance.tiKeyboard?k>>3:k>>4;
				if (instance.tiKeyboard && col==7 && row>0) --row;
				if (ki==col && ko==row) {code=k;break;}
			}
		}
		if (!instance.validKeys.contains(code)) throw std::invalid_argument("Unknown key. Use list_keys.");
		if (op=="tap") {
			if (held.contains(code)) throw std::invalid_argument("Release the held key first");
			instance.key(held,code,true);
			instance.key(held,code,false);
		} else instance.key(held,code,args.at("pressed"));
	}
	return {{"held",held}};
}

inline Json display(Instance& instance,const Json& args,const CE_Stream* io) {
	std::unique_lock lock(instance.mutex);
	if (!instance.latest || instance.closing) throw std::runtime_error("Instance unavailable");
	auto model=Json::from_msgpack(instance.hello);
	const unsigned w=model.at(6),h=model.at(7);
	if (args.at("op")=="keys") {
		Json keys=Json::array();
		for (auto& key:model.at(5)) keys.push_back({{"code",key.at(0)},{"binding",key.at(1)}});
		return keys;
	}
	if (args.at("op")=="status")
		return {{"name",model.at(2)},{"recording",!instance.recording.empty()},{"recordingFull",instance.recordingFull},
			{"held",instance.pluginKeys},{"width",w},{"height",h}};
	auto emit=[&](const Json& frame,uint64_t ms) {
		const auto& pixels=frame.at(3).get_binary();
		if (pixels.empty() || !io || !io->write || !io->write(io->context,pixels.data(),pixels.size(),ms))
			throw std::runtime_error("LCD transfer failed");
	};
	if (args.at("op")=="record") {
		if (args.at("start")) {
			if (instance.recording.empty()) {
				instance.recordedBytes=0;
				instance.recordingFull=false;
				instance.recordFrame();
			}
			return {{"recording",true}};
		}
		if (!io || !io->write) throw std::invalid_argument("No frame destination");
		if (instance.recording.empty()) throw std::runtime_error("No recording");
		auto frames=std::move(instance.recording);
		instance.recording.clear();
		const bool truncated=std::exchange(instance.recordingFull,false);
		lock.unlock();
		const auto end=std::chrono::steady_clock::now();
		for (size_t i=0;i<frames.size();++i) {
			auto next=i+1<frames.size()?frames[i+1].time:end;
			emit(Json::from_msgpack(*frames[i].packet),
				std::chrono::duration_cast<std::chrono::milliseconds>(next-frames[i].time).count());
		}
		return {{"recording",false},{"frames",frames.size()},{"truncated",truncated},{"width",w},{"height",h}};
	}
	auto latest=instance.latest;
	lock.unlock();
	auto frame=Json::from_msgpack(*latest);
	auto& alpha=frame.at(4).get_binary();
	Json icons=Json::object();
	for (size_t i=0;i<alpha.size();++i)
		if (model.at(10).at(i).is_array()) icons[model.at(10).at(i).at(3).get<std::string>()]=alpha[i];
	emit(frame,0);
	return {{"width",w},{"height",h},{"statusAlpha",icons},{"held",frame.at(5)}};
}
}
