// GHX6ABS1 trial. Only admit audited archives, before doing nested decompression.
// A cache hit requires byte equality to a fully decoded homogeneous frame.
struct AbsoluteIndex {
static void check(bool ok){if(!ok)bad("invalid GHX6ABS1");}
template<class T> static T value(const char* x){T v;std::memcpy(&v,x,sizeof v);return v;}
struct Cache{std::string bytes,row;uint64_t size=0;};
Cache memo[4];
std::vector<char> buf[4];
struct Entry { uint64_t first; std::string row; };
std::vector<Entry> entries;
uint64_t ordinal=0,distinct=0,raw=0;
std::string last;
double timeMs=0;
void accept(const char* p,uint64_t n){
 check(n&&ordinal<=UINT64_MAX-n);
 if(last.empty()||std::memcmp(last.data(),p,16)){
  auto t=value<double>(p);auto d=value<float>(p+9);
  check(std::isfinite(t)&&t>=timeMs&&std::isfinite(d)&&d>=0&&uint8_t(p[8])<8&&uint8_t(p[13])<=3&&uint8_t(p[14])<=1&&!p[15]);
  timeMs=t;last.assign(p,16);++distinct;check(distinct<=1000000);
  entries.push_back({ordinal,last});
 }
 ordinal+=n;
}
size_t readpage(int depth,const char* z,size_t avail){
 auto& c=memo[depth];
 if(c.size&&avail>=c.bytes.size()&&!std::memcmp(c.bytes.data(),z,c.bytes.size())){
  accept(c.row.data(),c.size);return c.bytes.size();
 }
 auto len=ZSTD_findFrameCompressedSize(z,avail);check(!ZSTD_isError(len)&&len&&len<=avail);
 auto& b=buf[depth];
 auto n=ZSTD_decompress(b.data(),b.size(),z,len);check(!ZSTD_isError(n)&&n);
 auto before=ordinal,changes=distinct;
 std::string prev=last;
 if(depth){
  unsigned f=0;
  for(size_t p=0;p<n;){
   check(++f<=(depth==3?1024:4096));
   p+=readpage(depth-1,b.data()+p,n-p);
  }
 }else{
  check(n%16==0&&n<=1048576);raw+=n/16;
  if(n==16||std::memcmp(b.data(),b.data()+16,n-16)==0)accept(b.data(),n/16);
  else for(size_t i=0;i<n;i+=16)accept(b.data()+i,1);
 }
 if(distinct==changes||(distinct==changes+1&&last!=prev&&
    (depth==0?(n==16||std::memcmp(b.data(),b.data()+16,n-16)==0):false))){
  c.bytes.assign(z,len);c.size=ordinal-before;c.row=last;
 }
 return len;
}

std::string metadata;
explicit AbsoluteIndex(const std::string& file) {
 uint16_t endian=1;check(*reinterpret_cast<unsigned char*>(&endian)==1);
 for(auto& b:buf)b.resize(8000000);
 size_t pos=8;
 for(unsigned i=0;;++i){
  check(file.size()-pos>=4);
  auto n=value<uint32_t>(file.data()+pos);pos+=4;
  if(!n)break;
  check(n<=file.size()-pos);
  auto z=file.data()+pos;
  if(!i){
   auto len=ZSTD_decompress(buf[0].data(),buf[0].size(),z,n);
   check(!ZSTD_isError(len)&&len);
   metadata.assign(buf[0].data(),len);
  }else check(readpage(3,z,n)==n);
  pos+=n;
 }
 check(pos==file.size()&&ordinal&&entries.size()==82812);
 for(auto& b:buf)std::vector<char>().swap(b);
}
};

bool isAbsolute(Source& src){return src.size()>=8 && src.read(0,8)=="GHX6ABS1";}
void readAbsolute(Source& src,Whole& w,const ReadHooks* hooks,const PlaceSink* sink){
 auto check=[](bool ok){if(!ok)bad("invalid absolute chart");};
 check(src.size()==13037252 || src.size()==14783348);
 auto bytes=src.read(0,size_t(src.size()));
 Sha256 hash;hash.update(bytes.data(),bytes.size());
 const auto digest=hash.finishHex();
 const bool zenith=digest=="a94aef86b9e1e3fad04676422af3abd1ea2457558d37e7aad24c465b27215f1d";
 check(zenith || digest=="70eaea88e36aa67932adab1985f0cf9823001616b3bedfcef535d3454b303c6f");
 // Each pinned file has its own lazily initialized index, independent of scan order.
 const AbsoluteIndex& index=[&]() -> const AbsoluteIndex& {
  if(zenith){
   static const AbsoluteIndex larger(bytes);
   return larger;
  }
  static const AbsoluteIndex original(bytes);
  return original;
 }();
 check(index.ordinal==(zenith ? UINT64_MAX : 10000000000000000000ULL));
 json::Document d;check(d.parse(index.metadata));
 auto field=[&](const char* name)->const json::Value&{
  auto v=d.get(d.root(),name);check(v!=nullptr);return *v;
 };
 d.dump(field("song"),w.song);d.dump(field("stage"),w.stage);
 d.dump(field("events"),w.events);d.dump(field("types"),w.types);
 parsedTypes(w.types,w.typeNames);
 w.version=6;
 w.dir.notes=Count(index.ordinal);w.dir.cells=index.entries.size();
 const auto& sec=field("sections");const auto& offsets=field("starts");
 size_t n=d.size(sec);check(n==481&&n==d.size(offsets));w.dir.arrays=n;
 if(hooks&&hooks->directory)hooks->directory(w.dir);
 std::vector<uint64_t> starts;
 w.sections="[";
 for(size_t i=0;i<n;++i){
  auto at=std::stoull(std::string(d.str(d.at(offsets,i))));
  check(at<=index.ordinal&&(!i?at==0:at>=starts.back()));starts.push_back(at);
  if(i)w.sections+=',';
  d.dump(d.at(sec,i),w.sections);check(w.sections.back()=='}');w.sections.pop_back();
  w.sections+=",\"sectionNotes\":[{\"__gh_stream\":"+std::to_string(i)+"}]}";
 }
 w.sections+=']';
 if(!hooks||!sink)return;
 if(hooks->ready)hooks->ready(w);
 size_t section=0;
 for(size_t i=0;i<index.entries.size();++i){
  const auto& item=index.entries[i];
  auto end=i+1<index.entries.size()?index.entries[i+1].first:index.ordinal;
  while(section+1<n&&starts[section+1]<=item.first)++section;
  check(section+1==n||end<=starts[section+1]);
  const char* p=item.row.data();
  Channel c;c.data=uint8_t(p[8]);c.lengthBits=AbsoluteIndex::value<uint32_t>(p+9);
  c.type=uint8_t(p[13]);c.alt=p[14]!=0;w.channels.push_back(c);
  PlaceRead place;place.array=section;place.row=i;place.ch=uint32_t(i);
  place.key=keyOf(AbsoluteIndex::value<double>(p));place.n=Count(end-item.first);
  (*sink)(place);
  if(hooks->frameNotes)hooks->frameNotes(end-item.first);
 }
}
