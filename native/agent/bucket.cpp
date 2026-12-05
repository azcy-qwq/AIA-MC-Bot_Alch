#include "engine.hpp"

namespace mc {
J Engine::fillLavaBucket(P seed){
  auto inv=inventory();
  if(count(inv,"lava_bucket"))return {{"filled","lava_bucket"}};
  if(!count(inv,"bucket"))throw Failure("missing_item","需要一个空桶");
  const auto live=status();
  const P origin=point(live.at("pos"));
  if(!live.value("on_ground",false))throw Failure("unsafe_navigation","取岩浆前需要站稳");
  auto found=api("findBlocks",{{"types",{"lava"}},{"radius",10},{"limit",64},{"properties",{{"level",0}}}});
  std::vector<P> sources{seed};
  for(const auto& b:found.value("blocks",J::array())){
    const auto p=point(b.at("pos"));
    if(p!=seed)sources.push_back(p);
  }
  // Only consider adjacent, supported steps. Never ask the pathfinder to cross the pool.
  std::map<P,P> parent{{origin,origin}};
  std::vector<P> banks{origin};
  for(size_t i=0;i<banks.size()&&i<72;i++){
    P here=banks[i];
    for(P d:dirs){
      const P col=add(here,d);
      if(std::hypot(col[0]-origin[0],col[2]-origin[2])>5)continue;
      for(int y:{0,1,-1}){
        const auto next=add(col,{0,y,0});
        if(parent.count(next)||std::abs(next[1]-origin[1])>3)continue;
        if(!stand(next)||(y>0&&!passable(block(add(here,{0,2,0}))))||(y<0&&!passable(block(add(next,{0,2,0})))))continue;
        parent[next]=here;banks.push_back(next);break;
      }
    }
  }
  struct Option{P bank,source;std::set<P> cover;double cost;};
  std::vector<Option> options;
  for(const P src:sources){
    const auto cell=block(src);
    if(name(cell)!="lava"||cell.value("properties",J::object()).value("level",J(0))!=0&&cell.value("properties",J::object()).value("level",J(0))!="0")continue;
    for(const P bank:banks){
      // Stay within interact's goNear radius and vanilla reach.
      const double dx=src[0]-bank[0],dy=src[1]-bank[1],dz=src[2]-bank[2];
      if(std::hypot(dx,dy,dz)>2.8||std::hypot(dx,dy-.77,dz)>4.2)continue;
      std::set<P> cover;
      bool possible=true;
      for(int i=0;i<40;i++){
        const double t=i/40.;
        P q={(int)std::floor(bank[0]+.5+dx*t),(int)std::floor(bank[1]+1.62+(dy-.77)*t),(int)std::floor(bank[2]+.5+dz*t)};
        if(q==src||air(block(q)))continue;
        // A low, non-load-bearing stone lip may hide the surface. Clear it only
        // from a dry bank above the source, without touching the bank's floor.
        if(q[1]<=src[1]||src[1]>=bank[1]||q==add(bank,{0,-1,0})||protectedAt(q)||!terrain(block(q))||falling(block(q))||ends(name(block(q)),"_ore")){possible=false;break;}
        cover.insert(q);
      }
      if(possible&&cover.size()<=2)options.push_back({bank,src,cover,cover.size()*100.+distance(origin,bank)+distance(bank,src)*.1});
    }
  }
  std::stable_sort(options.begin(),options.end(),[](const Option& a,const Option& b){return a.cost<b.cost;});
  P feet=origin;
  for(const auto& opt:options){
    if(feet!=origin&&feet!=opt.bank)break;
    if(feet!=opt.bank){
      std::vector<P> path;
      for(P p=opt.bank;p!=origin;p=parent.at(p))path.push_back(p);
      for(auto it=path.rbegin();it!=path.rend();++it){safeStand(*it);feet=rawMove(*it,true,feet);}
    }
    for(P q:opt.cover){
      if(air(block(q,true)))continue;
      api("dig",{{"pos",jp(q)},{"in_place",true},{"collect",false}});
      if(!air(block(q,true)))throw Failure("unsafe_navigation","岸边视线仍被方块或液体遮挡");
    }
    if(point(status()["pos"])!=opt.bank)throw Failure("unsafe_navigation","取液站位已改变");
    const auto receipt=api("interact",{{"item","bucket"},{"pos",jp(opt.source)}});
    inv=inventory();
    if(count(inv,"lava_bucket"))return {{"filled","lava_bucket"},{"source",jp(opt.source)},{"pos",jp(feet)}};
    if(!count(inv,"bucket"))throw Failure("bucket_unconfirmed","未确认获得岩浆桶",receipt);
  }
  throw Failure("resource_unavailable","附近没有从已探明岸边可取到的岩浆源",{{"banks",banks.size()},{"sources",sources.size()},{"options",options.size()},{"pos",jp(feet)}});
}
}
