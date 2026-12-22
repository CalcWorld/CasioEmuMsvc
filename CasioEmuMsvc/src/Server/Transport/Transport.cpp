#include "Transport.hpp"
#include <App.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#include <utility>
#include <stdexcept>

namespace casioemu::net {
namespace {
using Http=uWS::HttpResponse<false>;
using Loop=uWS::Loop;
struct Peer;
using Connection=std::shared_ptr<Peer>;
using Socket=uWS::WebSocket<false,true,Connection>;

Request capture(Http* res,uWS::HttpRequest* req) {
	Request r;
	r.method=req->getCaseSensitiveMethod();
	r.path=req->getUrl();
	r.remote_addr=res->getRemoteAddressAsText();
	for(auto [key,value]:*req) r.headers.emplace(key,value);
	if(r.path.ends_with("/panel")) r.version=req->getQuery("v");
	if(r.path=="/ws") r.id=req->getQuery("id");
	if(r.path.starts_with("/online-approval/")) r.grant=req->getQuery("approval_grant");
	return r;
}

std::string_view statusLine(int status) {
	switch(status) {
	case 200:return "200 OK";
	case 201:return "201 Created";
	case 202:return "202 Accepted";
	case 204:return "204 No Content";
	case 304:return "304 Not Modified";
	case 302:return "302 Found";
	case 400:return "400 Bad Request";
	case 401:return "401 Unauthorized";
	case 403:return "403 Forbidden";
	case 404:return "404 Not Found";
	case 405:return "405 Method Not Allowed";
	case 406:return "406 Not Acceptable";
	case 409:return "409 Conflict";
	case 413:return "413 Payload Too Large";
	case 422:return "422 Unprocessable Entity";
	case 502:return "502 Bad Gateway";
	case 503:return "503 Service Unavailable";
	default:return "500 Internal Server Error";
	}
}

// Background jobs own a request, never a borrowed uWS view. Only the loop
// may inspect the response pointer, which onAborted invalidates.
struct Pending {
	Http* res;
	Request request;
};
class Jobs {
	std::mutex mutex;
	std::condition_variable changed;
	std::deque<std::function<void()>> jobs;
	bool done=false;
	std::vector<std::thread> threads;
public:
	explicit Jobs(int count) {
		for(int i=0;i<count;++i) threads.emplace_back([this] {
			for(;;) {
				std::unique_lock lock(mutex);
				changed.wait(lock,[this]{return done||!jobs.empty();});
				if(done) return;
				auto job=std::move(jobs.front());
				jobs.pop_front();
				lock.unlock();
				job();
			}
		});
	}
	~Jobs() {
		{ std::lock_guard lock(mutex); done=true; }
		changed.notify_all();
		for(auto& t:threads) t.join();
	}
	bool post(std::function<void()> job) {
		std::lock_guard lock(mutex);
		if(jobs.size()>=128) return false;
		jobs.push_back(std::move(job));
		changed.notify_one();
		return true;
	}
};

// Keep one file block per response. A short write resumes at the offset uWS
// actually accepted. File reads (including slow model storage) stay off-loop.
struct Transfer : std::enable_shared_from_this<Transfer> {
	Loop* loop=Loop::get();
	Jobs* jobs;
	std::shared_ptr<Pending> work;
	std::shared_ptr<std::ifstream> file;
	size_t size;
	std::string block;

	void read(size_t offset) {
		auto self=shared_from_this();
		if(!jobs->post([self,offset] {
			self->block.resize(std::min<size_t>(64*1024,self->size-offset));
			const bool ok=bool(self->file->read(self->block.data(),self->block.size()));
			self->loop->defer([self,offset,ok] {
				auto* res=self->work->res;
				if(!res) return;
				if(!ok) {res->close();return;}
				res->onWritable([self,offset](uintmax_t written) {
					return self->write(size_t(written)-offset);
				});
				self->write(0);
			});
		})) work->res->close();
	}
	bool write(size_t skip) {
		auto* res=work->res;
		auto [ok,done]=res->tryEnd(std::string_view(block).substr(skip),size);
		if(done) work->res=nullptr;
		else if(ok) {
			res->onWritable(nullptr);
			read(size_t(res->getWriteOffset()));
		}
		return ok;
	}
};

void respond(const std::shared_ptr<Pending>& work,Response& reply,Jobs& jobs) {
	auto* res=work->res;
	res->writeStatus(statusLine(reply.status));
	for(auto& [key,value]:reply.headers) res->writeHeader(key,value);
	const auto body=reply.staticBody.empty()?std::string_view(reply.body):reply.staticBody;
	if(reply.status==304) res->endWithoutBody();
	else if(work->request.method=="HEAD") res->endWithoutBody(reply.fileSize?reply.fileSize:body.size());
	else if(reply.file && reply.fileSize) {
		auto transfer=std::make_shared<Transfer>();
		transfer->jobs=&jobs;
		transfer->work=work;
		transfer->file=std::move(reply.file);
		transfer->size=reply.fileSize;
		transfer->read(0);
		return;
	} else res->end(body);
	work->res=nullptr;
}

struct Peer : std::enable_shared_from_this<Peer> {
	Socket* socket=nullptr;
	Session session;
	static constexpr size_t compressionThreshold=1024;
	std::atomic<bool> queued=false;
	Loop* loop=Loop::get();

	// At most one pending notification per tab. Pipe threads only enqueue
	// work; the loop takes the latest LCD/stream values when writable.
	void schedule() {
		if(queued.exchange(true)) return;
		loop->defer([weak=weak_from_this()] {
			if(auto peer=weak.lock()) {
				peer->queued=false;
				peer->flush();
			}
		});
	}
	void flush() {
		if(!socket || socket->getBufferedAmount()) return;
		for(int i=0;i<32;++i) {
			auto packet=session.next();
			if(!packet) return;
			if(packet->empty()) {socket->end(1000);return;}
			auto status=socket->send(*packet,uWS::BINARY,packet->size()>=compressionThreshold);
			if(status==Socket::DROPPED) {socket->end(1013);return;}
			if(status==Socket::BACKPRESSURE) return; // accepted: resume on drain, never resend
		}
		schedule();
	}
	void close() {
		socket=nullptr;
		if(session.disconnect) session.disconnect();
		session={};
	}
};

void failure(Http* res,int status,std::string_view body) {
	res->writeStatus(statusLine(status))->writeHeader("Content-Type","application/json")
		->writeHeader("Cache-Control","no-store")->end(body,true);
}
}

bool Service::run(const std::atomic<bool>& stopping) {
	bool restart=false;
	auto* loop=Loop::get();
	uWS::App app;
	Jobs jobs(connect?8:2);
	if (connect) {
		uWS::App::WebSocketBehavior<Connection> behavior;
		behavior.compression=uWS::CompressOptions(uWS::SHARED_COMPRESSOR | uWS::SHARED_DECOMPRESSOR);
		behavior.maxPayloadLength=maxPayload;
		behavior.maxBackpressure=1024*1024;
		behavior.upgrade=[this](Http* res,uWS::HttpRequest* req,us_socket_context_t* context) {
			auto peer=std::make_shared<Peer>();
			peer->session=connect(capture(res,req),[weak=std::weak_ptr<Peer>(peer)]{
				if(auto p=weak.lock()) p->schedule();
			});
			if(!peer->session.next) return failure(res,404,R"({"error":"not-found"})");
			res->upgrade<Connection>(std::move(peer),req->getHeader("sec-websocket-key"),{},
				req->getHeader("sec-websocket-extensions"),context);
		};
		behavior.open=[](Socket* ws) {
			auto p=*ws->getUserData();
			p->socket=ws;
			p->schedule();
		};
		behavior.message=[](Socket* ws,std::string_view raw,uWS::OpCode op) {
			auto p=*ws->getUserData();
			if(op!=uWS::BINARY || !p->session.message(raw)) ws->end(1008);
		};
		behavior.drain=[](Socket* ws){ (*ws->getUserData())->schedule(); };
		behavior.close=[](Socket* ws,int,std::string_view){ (*ws->getUserData())->close(); };
		app.ws<Connection>("/ws",std::move(behavior));
	}
	app.any("/*",[this,loop,&jobs,&restart](Http* res,uWS::HttpRequest* req) {
		auto work=std::make_shared<Pending>(Pending{res,capture(res,req)});
		res->onAborted([work]{work->res=nullptr;});
		const size_t limit=httpBodyLimit?httpBodyLimit:
            work->request.path=="/api/local/import"?16*1024*1024:4*1024*1024;
		auto submit=[this,loop,&jobs,work,&restart] {
			if(!jobs.post([this,loop,work,&jobs,&restart] {
				Response reply;
				try {reply=http(work->request);}
				catch(...) {reply.status=500;reply.set_content(R"({"error":"internal"})","application/json");}
				loop->defer([work,&jobs,reply=std::move(reply),&restart]() mutable {
					if(auto* target=work->res) {
						target->cork([&]{respond(work,reply,jobs);});
						// Only request shutdown after acknowledging the management request.
						if (reply.restart) restart=true;
					}
				});
			})) failure(work->res,503,R"({"error":"busy"})");
		};
		if(!req->getHeader("content-length").empty() || !req->getHeader("transfer-encoding").empty()) {
			res->onData([work,submit,limit](std::string_view chunk,bool last) {
				if(!work->res) return;
				if(chunk.size()>limit-work->request.body.size()) {
					auto* target=std::exchange(work->res,nullptr);
					return failure(target,413,R"({"error":"payload-too-large"})");
				}
				work->request.body.append(chunk);
				if(last) submit();
			});
		} else submit();
	});
	bool bound=false;
	app.listen(host,port,LIBUS_LISTEN_EXCLUSIVE_PORT,[&](auto* socket){bound=socket!=nullptr;});
	if(!bound) throw std::runtime_error("Cannot listen on "+host+":"+std::to_string(port));
	if (onListen) onListen();
	struct Shutdown {const std::atomic<bool>& stop;uWS::App& app;bool& restart;} state{stopping,app,restart};
	auto* timer=us_create_timer((us_loop_t*)loop,0,sizeof(Shutdown*));
	*static_cast<Shutdown**>(us_timer_ext(timer))=&state;
	us_timer_set(timer,[](us_timer_t* t) {
		auto& state=**static_cast<Shutdown**>(us_timer_ext(t));
		if(state.stop || state.restart) {
			us_timer_close(t);
			state.app.close();
		}
	},100,100);
	app.run();
	return restart;
}
}
