// Private to Diagnostics.cpp, inside the logger anonymous namespace.
struct SnapshotFile {
    fs::path directory,path;
    size_t size=0;
    std::optional<FileIdentity> identity;
    ~SnapshotFile(){
        std::error_code ec;
        if(identity) {
            SafeReader file(path);
            if(file.valid&&file.identity==*identity)fs::remove(path,ec);
        }
        fs::remove(directory,ec);
    }
};
// The exported file's native read handle is also non-inheritable. A
// concurrently started worker cannot accidentally keep an unlinked 8 MiB
// snapshot alive through an inherited std::ifstream descriptor.
class SnapshotBuffer final:public std::streambuf {
    SafeReader reader;
    uint64_t offset=0;
    std::array<char,16384> data{};
    int_type underflow() override {
        if(gptr()&&gptr()<egptr())return traits_type::to_int_type(*gptr());
        if(offset>=reader.size)return traits_type::eof();
        auto n=reader.read(offset,data.data(),static_cast<size_t>((std::min)(uint64_t(data.size()),reader.size-offset)));
        if(!n)return traits_type::eof();
        offset+=n;setg(data.data(),data.data(),data.data()+n);
        return traits_type::to_int_type(*gptr());
    }
public:
    explicit SnapshotBuffer(const fs::path& path):reader(path){}
    bool valid(size_t size,const std::optional<FileIdentity>& identity) const {
        return identity&&reader.valid&&reader.size==size&&reader.identity==*identity;
    }
};
class SnapshotInput final:public std::istream {
    std::shared_ptr<SnapshotFile> snapshot;
    SnapshotBuffer buffer;
public:
    explicit SnapshotInput(std::shared_ptr<SnapshotFile> file):
        std::istream(nullptr),snapshot(std::move(file)),buffer(snapshot->path) {
        rdbuf(&buffer);
        if(!buffer.valid(snapshot->size,snapshot->identity))setstate(std::ios::failbit);
    }
};

bool record(std::string_view line) {
    return line.size()>36 && line[4]=='-' && line[7]=='-' && line[10]==' ' &&
        line.find(" [casioemu] [")!=line.npos;
}
// Read only the size captured at open, ignoring a raced/partial final record.
// Windows handles permit renames while an old rotation is still being read.
void copyRecords(NativeWriter& out,const SafeReader& file,size_t& budget,bool& truncated) {
    if(!file.valid||!file.size)return;
    if(!budget){truncated=true;return;}
    auto start=file.size>budget?file.size-budget:0;
    bool skip=start!=0;
    if(skip)truncated=true;
    std::string line;
    char block[16384];
    for(uint64_t offset=start;offset<file.size;) {
        auto bytes=file.read(offset,block,static_cast<size_t>((std::min)(uint64_t(sizeof(block)),file.size-offset)));
        if(!bytes){truncated=true;break;}
        offset+=bytes;
        for(size_t i=0;i<bytes;++i) {
            if(block[i]=='\n') {
                if(!skip && record(line)) {
                    if(line.size()+1>budget){truncated=true;return;}
                    out.write(line.data(),line.size());out.put('\n');budget-=line.size()+1;
                } else if(!skip)truncated=true;
                line.clear();skip=false;
            } else if(!skip) {
                if(line.size()<4096)line.push_back(block[i]);
                else {line.clear();skip=true;truncated=true;}
            }
        }
    }
    if(!line.empty())truncated=true;
}
void copySession(NativeWriter& out,const fs::path& dir,size_t& budget,bool& truncated) {
    std::set<std::string> stems;
    std::error_code ec;
    for(fs::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)) {
        auto name=filename(it->path());
        if(name.ends_with(".lck") && writerName(std::string_view(name).substr(0,name.size()-4)))
            stems.insert(name.substr(0,name.size()-4));
    }
    if(ec)truncated=true;
    for(const auto& stem:stems) {
        std::vector<std::pair<std::string,std::unique_ptr<SafeReader>>> files;
        {
            // Briefly coordinate worker-group deletion while opening handles,
            // not while copying the potentially slow file contents.
            std::unique_ptr<Lease> group,active;
            if(stem!="host") {
                group=std::make_unique<Lease>(dir/".workers",false);
                if(!group->lock(false,250ms)){truncated=true;continue;}
                active=std::make_unique<Lease>(dir/(stem+".active"),false);
                if(!active->lock(false)){truncated=true;continue;}
            }
            Lease lease(dir/(stem+".lck"),false);
            if(!lease.lock(false,250ms)){truncated=true;continue;}
            for(size_t i=0;i<=historyFiles;++i) {
                auto name=stem+(i?"."+std::to_string(i):"")+".log";
                auto file=std::make_unique<SafeReader>(dir/name);
                if(file->valid && file->size)files.emplace_back(name,std::move(file));
            }
        }
        for(const auto& [name,file]:files) {
            std::string heading="\n--- "+filename(dir)+" / "+name+" ---\n";
            if(budget<heading.size()+1){truncated=true;return;}
            out<<heading;budget-=heading.size();
            copyRecords(out,*file,budget,truncated);
        }
    }
}
