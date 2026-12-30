#include <zstd.h>
#include <vector>
#include <fstream>
#include <iostream>
#include <array>
#include <cstring>
#include <cstdint>
#include <stdexcept>
using namespace std;
void check(bool v){if(!v)throw runtime_error("invalid input");}
string load(const char* p){ifstream f(p,ios::binary);check(bool(f));return string(istreambuf_iterator<char>(f),{});}
string pack(const string& b){
 static vector<char> z(9000000);
 check(b.size()&&b.size()<=8000000);
 auto n=ZSTD_compress(z.data(),z.size(),b.data(),b.size(),1);
 check(!ZSTD_isError(n));return string(z.data(),n);
}
constexpr uint64_t cap[]={65536,1ULL<<28,1ULL<<40,1ULL<<50};
vector<uint64_t> start;
string keys;
size_t j=0;
array<string,4> memo;
array<size_t,4> owner;
string page(int level,uint64_t a,uint64_t end){
 while(start[j+1]<=a)++j;
 bool uniform=end-a==cap[level] && start[j+1]>=end;
 if(uniform&&owner[level]==j+1)return memo[level];
 string buf;
 if(!level){
  buf.resize((end-a)*16);
  size_t offset=0;
  while(a<end){
   while(start[j+1]<=a)++j;
   size_t n=min(end,start[j+1])-a;
   const char* key=keys.data()+17*j;
   char* dest=buf.data()+offset;
   memcpy(dest,key+2,15);dest[15]=0;
   for(size_t k=1;k<n;k*=2)memcpy(dest+16*k,dest,16*min(n-k,k));
   offset+=16*n;a+=n;
  }
 }else{
  for(;a<end;){
   auto next=a+min(end-a,cap[level-1]);
   buf+=page(level-1,a,next);check(buf.size()<=8000000);a=next;
  }
 }
 auto z=pack(buf);
 if(uniform){memo[level]=z;owner[level]=j+1;}
 return z;
}
int main(int argc,char**argv){
 check(argc==6);uint16_t e=1;check(*(unsigned char*)&e==1);
 string meta=load(argv[1]);keys=load(argv[2]);string boundaries=load(argv[3]);
 check(keys.size()&&keys.size()%17==0&&keys.size()/17*8==boundaries.size());
 start.resize(keys.size()/17);memcpy(start.data(),boundaries.data(),boundaries.size());
 uint64_t total=stoull(argv[4]);start.push_back(total);check(start.front()==0);
 for(size_t i=1;i<start.size();i++)check(start[i]>start[i-1]);
 ofstream out(argv[5],ios::binary);out.write("GHX6ABS1",8);
 auto emit=[&](const string& b){uint32_t n=b.size();out.write((char*)&n,4);out.write(b.data(),n);check(bool(out));};
 emit(pack(meta));
 for(uint64_t a=0;a<total;){
  auto end=a+min(total-a,cap[3]);emit(page(3,a,end));a=end;
 }
 out.write("\0\0\0\0",4);out.flush();check(bool(out));cout<<out.tellp()<<endl;
}
