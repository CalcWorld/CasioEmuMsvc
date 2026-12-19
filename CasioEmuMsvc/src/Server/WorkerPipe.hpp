#pragma once
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace casioemu {
// Independent ends: one thread reads, another writes. Closing the writer
// signals EOF without sharing stdout/stderr with emulator diagnostics.
struct PipeEnd {
#ifdef _WIN32
	using Handle = HANDLE;
	static constexpr Handle invalid = nullptr;
#else
	using Handle = int;
	static constexpr Handle invalid = -1;
#endif
	Handle value = invalid;
	PipeEnd() = default;
	PipeEnd(const PipeEnd&) = delete;
	PipeEnd(PipeEnd&& other) noexcept : value(std::exchange(other.value,invalid)) {}
	~PipeEnd() { close(); }
	void close() {
		if(value==invalid) return;
#ifdef _WIN32
		CloseHandle(value);
#else
		::close(value);
#endif
		value=invalid;
	}
	bool transfer(void* data,size_t length,bool writing) const {
		auto* cursor=static_cast<char*>(data);
		while(length) {
#ifdef _WIN32
			DWORD count=0;
			if(!(writing ? WriteFile(value,cursor,DWORD(length),&count,nullptr)
			             : ReadFile(value,cursor,DWORD(length),&count,nullptr)) || !count) return false;
#else
			auto count=writing ? ::write(value,cursor,length) : ::read(value,cursor,length);
			if(count<0 && errno==EINTR) continue;
			if(count<=0) return false;
#endif
			length-=count;
			cursor+=count;
		}
		return true;
	}
};

struct WorkerPipe {
	PipeEnd input, output;
	// Also carries the initial online archive or local path before MessagePack.
	static constexpr size_t maxBytes=128u*1024*1024;
	bool send(const char* data,size_t size) const {
		if(!size || size>maxBytes) return false;
		uint8_t header[4];
		for(unsigned i=0;i<4;++i) header[i]=uint8_t(size>>(8*i));
		return output.transfer(header,4,true) && output.transfer(const_cast<char*>(data),size,true);
	}
	bool read(std::string& packet,size_t limit=maxBytes) const {
		uint8_t header[4];
		if(!input.transfer(header,4,false)) return false;
		uint32_t length=0;
		for(unsigned i=0;i<4;++i) length|=uint32_t(header[i])<<(8*i);
		if(!length || length>limit) return false;
		packet.resize(length);
		return input.transfer(packet.data(),length,false);
	}
	bool inherit(std::string_view handles) {
#ifdef _WIN32
		uintptr_t in=0,out=0;
		auto end=handles.data()+handles.size();
		auto a=std::from_chars(handles.data(),end,in);
		if(a.ec!=std::errc{} || a.ptr==end || *a.ptr!=',') return false;
		auto b=std::from_chars(a.ptr+1,end,out);
		if(b.ec!=std::errc{} || b.ptr!=end || !in || !out || in==out) return false;
		input.value=reinterpret_cast<HANDLE>(in);
		output.value=reinterpret_cast<HANDLE>(out);
		return GetFileType(input.value)==FILE_TYPE_PIPE && GetFileType(output.value)==FILE_TYPE_PIPE &&
			SetHandleInformation(input.value,HANDLE_FLAG_INHERIT,0) &&
			SetHandleInformation(output.value,HANDLE_FLAG_INHERIT,0);
#else
		if(handles!="ipc") return false;
		input.value=3; output.value=4;
		return fcntl(3,F_SETFD,FD_CLOEXEC)==0 && fcntl(4,F_SETFD,FD_CLOEXEC)==0;
#endif
	}
};
}
