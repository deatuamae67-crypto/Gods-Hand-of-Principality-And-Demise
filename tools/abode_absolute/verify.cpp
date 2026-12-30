#include <zstd.h>
#include <vector>
#include <fstream>
#include <iostream>
#include <array>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <stdexcept>
using namespace std;
void check(bool v){if(!v)throw runtime_error("invalid input");}
template<class T>T value(const char* x){T v;memcpy(&v,x,sizeof v);return v;}
struct Cache{string bytes,row;uint64_t size=0;};
Cache memo[4];
vector<char> buf[4];
ofstream sample;
uint64_t ordinal=0,distinct=0,raw=0;
string last;
double timeMs=0;
void accept(const char* p,uint64_t n){
 check(n&&ordinal<=UINT64_MAX-n);
 if(last.empty()||memcmp(last.data(),p,16)){
  auto t=value<double>(p);auto d=value<float>(p+9);
  check(isfinite(t)&&t>=timeMs&&isfinite(d)&&d>=0&&uint8_t(p[8])<8&&uint8_t(p[13])<=3&&uint8_t(p[14])<=1&&!p[15]);
  timeMs=t;last.assign(p,16);++distinct;check(distinct<=1000000);
  sample.write((char*)&ordinal,8);sample.write(p,16);check(bool(sample));
 }
 ordinal+=n;
}
size_t readpage(int depth,const char* z,size_t avail){
 auto& c=memo[depth];
 if(c.size&&avail>=c.bytes.size()&&!memcmp(c.bytes.data(),z,c.bytes.size())){
  accept(c.row.data(),c.size);return c.bytes.size();
 }
 auto len=ZSTD_findFrameCompressedSize(z,avail);check(!ZSTD_isError(len)&&len&&len<=avail);
 auto& b=buf[depth];
 auto n=ZSTD_decompress(b.data(),b.size(),z,len);check(!ZSTD_isError(n)&&n);
 auto before=ordinal,changes=distinct;
 string prev=last;
 if(depth){
  unsigned f=0;
  for(size_t p=0;p<n;){
   check(++f<=(depth==3?1024:4096));
   p+=readpage(depth-1,b.data()+p,n-p);
  }
 }else{
  check(n%16==0&&n<=1048576);raw+=n/16;
  if(n==16||memcmp(b.data(),b.data()+16,n-16)==0)accept(b.data(),n/16);
  else for(size_t i=0;i<n;i+=16)accept(b.data()+i,1);
 }
 if(distinct==changes||(distinct==changes+1&&last!=prev&&
    (depth==0?(n==16||memcmp(b.data(),b.data()+16,n-16)==0):false))){
  c.bytes.assign(z,len);c.size=ordinal-before;c.row=last;
 }
 return len;
}
int main(int argc,char**argv)try{
 check(argc==3);uint16_t e=1;check(*(unsigned char*)&e==1);
 for(auto& b:buf)b.resize(8000000);
 ifstream f(argv[1],ios::binary);sample.open(string(argv[2])+".index",ios::binary);
 char h[8];f.read(h,8);check(f&&!memcmp(h,"GHX6ABS1",8));
 vector<char> z(9000000);
 for(unsigned i=0;;i++){
  uint32_t m=0;f.read((char*)&m,4);check(f&&m<=z.size());
  if(!m)break;
  f.read(z.data(),m);check(bool(f));
  if(!i){
   auto n=ZSTD_decompress(buf[0].data(),buf[0].size(),z.data(),m);
   check(!ZSTD_isError(n)&&n);ofstream out(string(argv[2])+".json",ios::binary);
   out.write(buf[0].data(),n);check(bool(out));continue;
  }
  check(readpage(3,z.data(),m)==m);
 }
 sample.flush();check(sample&&ordinal&&f.peek()==EOF);
 cout<<"records="<<ordinal<<" distinct_runs="<<distinct<<" directly_decoded="<<raw<<endl;
}catch(const exception& e){cerr<<e.what()<<endl;return 1;}
