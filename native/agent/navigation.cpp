#include "engine.hpp"
namespace mc {
P Engine::resolveWalkLanding(P target){
  observe({add(target,{0,-1,0}),target,add(target,{0,1,0})});
  if(name(block(target))!="nether_portal")return target;
  // Older spectator clients can select a cell halfway up the portal.
  while(name(block(add(target,{0,-1,0})))=="nether_portal")target[1]--;
  manualPortalLanding=target;
  return target;
}
P Engine::rawMove(P p,bool requireStand,std::optional<P> knownOrigin){
  J origin=knownOrigin?J::array({(*knownOrigin)[0]+0.5,(*knownOrigin)[1],(*knownOrigin)[2]+0.5}):status()["pos"];
  const double actualDistance=std::hypot(origin[0].get<double>()-p[0]-0.5,origin[1].get<double>()-p[1],origin[2].get<double>()-p[2]-0.5);
  if(actualDistance>10.01)throw Failure("segment_too_long","单次移动目标不可超过10格");
  if(requireStand&&!knownOrigin)safeStand(p);
  progress("navigate",{{"target",jp(p)},{"segmentDistance",actualDistance}});
  // The public API's goNear short-circuits at range + 0.5. A positive
  // radius can accept the adjacent cell, which construction cannot use.
  // moveTo returns the authoritative final position; reuse it instead of
  // paying another status round trip between consecutive movement segments.
  auto moved=api("moveTo",{{"x",p[0]+0.5},{"y",p[1]},{"z",p[2]+0.5},{"range",0}});
  J reported=moved.value("result",moved), actualJson=reported.value("pos",J());
  auto s=actualJson.is_array()&&actualJson.size()==3?J{{"pos",actualJson}}:status();
  auto actual=point(s["pos"]);if(actual!=p)throw Failure("navigation_failed","移动后所在方块不符合当前段目标",{{"target",jp(p)},{"actual",s["pos"]}});
  if(requireStand&&!knownOrigin)safeStand(actual);
  if(manualPortalLanding==actual)return actual;
  // Downstairs has no support precondition. Record the reached cell only
  // after observing its actual support and clearance, so it can be reused.
  if(knownOrigin||requireStand||stand(actual)){auto& cells=state["traversedCells"];if(!cells.is_object())cells=J::object();if(cells.size()>=8192)cells.erase(cells.begin());cells[dimension+":"+jp(actual).dump()]=wallms();save();}
  return actual;
}
std::vector<P> Engine::localPath(P start,P goal){
  // Small fallback graph of observed, safe walking cells. HTTP A* remains the
  // normal pathfinder; never scan an unbounded world through individual RPCs.
  struct Node{double f;P p;bool operator<(const Node& n)const{return f>n.f;}};
  std::priority_queue<Node> open;std::map<P,double> costs;std::map<P,P> parent;costs[start]=0;open.push({distance(start,goal),start});int explored=0;
  while(!open.empty()&&explored++<48){P p=open.top().p;open.pop();if(p==goal){std::vector<P> out;while(p!=start){out.push_back(p);p=parent[p];}std::reverse(out.begin(),out.end());return out;}
    std::vector<P> next;for(auto v:dirs)next.push_back(add(p,v));std::sort(next.begin(),next.end(),[&](P a,P b){return distance(a,goal)<distance(b,goal);});
    std::vector<P> observations{add(p,{0,2,0})};
    for(P level:next)for(int y=-2;y<=2;y++)observations.push_back(add(level,{0,y,0}));
    observe(observations);
    for(P level:next)for(int dy:{0,1,-1}){P n=add(level,{0,dy,0});if(distance(n,start)>10||!stand(n)||(dy>0&&!passable(block(add(p,{0,2,0})))))continue;double cost=costs[p]+1+.4*std::abs(dy);if(!costs.count(n)||cost<costs[n]){costs[n]=cost;parent[n]=p;open.push({cost+distance(n,goal),n});}}
  }return {};
}
bool Engine::recordedPassage(P feet){
  if(state.value("traversedCells",J::object()).contains(dimension+":"+jp(feet).dump()))return true;
  auto onSegment=[&](const J& a,const J& b){if(!a.is_array()||!b.is_array())return false;P start=point(a),end=point(b);if(start[1]!=feet[1]||end[1]!=feet[1])return false;if(start[0]==end[0])return feet[0]==start[0]&&feet[2]>=std::min(start[2],end[2])&&feet[2]<=std::max(start[2],end[2]);if(start[2]==end[2])return feet[2]==start[2]&&feet[0]>=std::min(start[0],end[0])&&feet[0]<=std::max(start[0],end[0]);return false;};
  for(const auto& lane:state.value("fishboneRoutes",J::object())){
    // Selecting a new lane inserts a provisional null record before entry
    // checks. Failed selections can also leave such records on disk.
    if(!lane.is_object())continue;
    if(lane.value("dimension",std::string())!=dimension)continue;
    if(onSegment(lane.value("origin",J()),lane.value("end",J())))return true;
    for(const auto& branch:lane.value("branches",J::array()))if(onSegment(branch.value("hub",J()),branch.value("end",J())))return true;
  }
  return false;
}
bool Engine::exposedAhead(P next,P forward){
  P side={-forward[2],0,forward[0]};
  std::vector<P> adjacent;
  for(int sign:{-1,1}){P q=add(next,{side[0]*sign,0,side[2]*sign});adjacent.push_back(q);adjacent.push_back(add(q,{0,1,0}));}
  observe(adjacent);
  for(int sign:{-1,1}){
    P q=add(next,{side[0]*sign,0,side[2]*sign});
    if(air(block(q))&&air(block(add(q,{0,1,0})))){
      // A recorded crossing is a route, not evidence of a new cavern. Its
      // geometry must still be freshly valid; history alone never permits it.
      if(recordedPassage(q)&&support(block(add(q,{0,-1,0}),true)))continue;
      return true;
    }
  }
  return false;
}
static void faceProbes(std::vector<P>& probes,const std::vector<P>& cells){
  for(P p:cells){
    probes.push_back(p);
    for(P d:{dirs[0],dirs[1],dirs[2],dirs[3],P{0,1,0},P{0,-1,0}})probes.push_back(add(p,d));
  }
}
void Engine::mineExposed(P checkpoint,std::set<P> pending,std::vector<P>* harvested,bool ironWork){
  std::set<P> visited;
  bool attempted=false;
  while(!pending.empty()){
    auto next=pending.begin();
    if(ironWork){
      auto iron=std::find_if(pending.begin(),pending.end(),[&](P pos){return name(block(pos)).find("iron_ore")!=std::string::npos;});
      if(iron!=pending.end())next=iron;
    }
    P q=*next;pending.erase(next);
    if(!visited.insert(q).second||protectedAt(q))continue;
    const auto b=block(q,true);const auto ore=name(b);
    if(!ends(ore,"_ore")||!b.value("diggable",true))continue;
    attempted=true;
    try{harvestOre(q);}
    catch(const Failure& e){
      if(e.code=="insufficient_tool_tier"||e.code=="missing_tool"){deferOre(q,ore,e.details.value("requiredTier",1));continue;}
      if(e.code=="unreachable"||e.code=="path_not_found"||e.code=="unsafe_excavation"||e.code=="falling_block_risk"||e.code=="out_of_reach"){
        progress("ore_access_blocked",{{"pos",jp(q)},{"code",e.code}});continue;
      }
      throw;
    }
    if(harvested)harvested->push_back(q);
    progress("incidental_ore",{{"pos",jp(q)},{"block",ore},{"source",jp(checkpoint)},{"collected",true}});
    std::vector<P> neighbors;
    for(P d:{dirs[0],dirs[1],dirs[2],dirs[3],P{0,1,0},P{0,-1,0}}){
      P n=add(q,d);if(!visited.count(n))neighbors.push_back(n);
    }
    observe(neighbors,true);
    for(P n:neighbors)if(ends(name(block(n)),"_ore"))pending.insert(n);
  }
  if(attempted&&point(status(false)["pos"])!=checkpoint)restoreMiningPosition(checkpoint);
}
// The cells belong to one adjacent face, all within reach from this stand.
void Engine::clearMiningFace(const std::vector<P>& cells){
  static const std::set<std::string> rock={"stone","deepslate","granite","andesite","diorite","tuff","cobblestone","cobbled_deepslate","calcite","basalt","smooth_basalt","blackstone","netherrack"};
  std::vector<P> checks;
  faceProbes(checks,cells);
  observe(checks);
  std::vector<std::pair<P,std::string>> cuts;
  bool stable=true;
  for(P p:cells){
    const auto b=block(p);
    if(passable(b))continue;
    const auto roof=block(add(p,{0,1,0}));
    if(!rock.count(name(b))||protectedAt(p)||!b.value("diggable",true)||falling(roof))stable=false;
    for(P d:{P{0,1,0},dirs[0],dirs[1],dirs[2],dirs[3]}){
      const auto neighbor=block(add(p,d));
      if(name(neighbor).empty()||name(neighbor)=="void_air"||liquid(neighbor))stable=false;
      auto properties=neighbor.value("properties",J());
      if(properties.is_object()&&properties.contains("waterlogged")&&(properties["waterlogged"]==true||properties["waterlogged"]=="true"))
        throw Failure("unsafe_excavation","开挖面邻接含水方块",{{"pos",jp(p)}});
    }
    cuts.emplace_back(p,name(b));
  }
  size_t done=0;
  if(stable&&!cuts.empty()){
    tool(false,cuts.front().second);
    while(done<cuts.size()){
      const auto& [p,expected]=cuts[done];
      auto receipt=api("dig",{{"pos",jp(p)},{"collect",false}});
      const bool confirmed=receipt.is_object()&&receipt.contains("dug")&&receipt["dug"]==expected;
      if(!confirmed&&!air(block(p,true)))throw Failure("dig_not_applied","开挖回执与现场不符",{{"pos",jp(p)},{"expected",expected}});
      ++blocksDug;
      ++done;
      if(!confirmed||receipt.contains("warning")||!receipt.contains("tool")||!receipt["tool"].is_string()||
         !ends(receipt["tool"].get<std::string>(),"_pickaxe"))break;
    }
  }
  for(;done<cuts.size();++done){
    const P p=cuts[done].first;
    const auto b=block(p,true);
    if(passable(b))continue;
    tool(ends(name(b),"_log"),name(b));
    dig(p,ends(name(b),"_ore"),false,false);
  }
}
// Read the surfaces after the server has applied the cuts and movement.
// Air already present at the start of a step exposes its neighbours too.
static std::set<P> scanOpenFaces(Engine& engine,const std::vector<P>& passage,P checkpoint){
  std::vector<P> probes;
  faceProbes(probes,passage);
  engine.observe(probes,true);
  std::set<P> ores;
  std::set<P> slots;
  for(P p:passage){
    if(!passable(engine.block(p)))continue;
    for(P d:{dirs[0],dirs[1],dirs[2],dirs[3],P{0,1,0},P{0,-1,0}}){
      P neighbor=add(p,d);
      if(ends(name(engine.block(neighbor)),"_ore"))ores.insert(neighbor);
      if(neighbor[1]==p[1]&&air(engine.block(neighbor))&&
         std::find(passage.begin(),passage.end(),neighbor)==passage.end()&&
         !engine.recordedPassage(neighbor))slots.insert(neighbor);
    }
  }
  // Look one face into new side openings, without a radius scan per tunnel block.
  if(!slots.empty()){
    std::vector<P> faces;
    faceProbes(faces,std::vector<P>(slots.begin(),slots.end()));
    engine.observe(faces);
    for(P q:faces)if(ends(name(engine.block(q)),"_ore"))ores.insert(q);
  }
  if(!ores.empty())engine.progress("exposed_ores_found",{{"checkpoint",jp(checkpoint)},{"ores",ores}});
  return ores;
}
void Engine::corridor(P target,std::string material,bool allowOpenSpace,bool sweep,bool ironWork,std::optional<P> origin){
  P feet=origin?*origin:point(status()["pos"]);if(feet[1]!=target[1])throw Failure("bad_args","水平施工前必须到同一高度");
  while(feet!=target){P v=std::abs(target[0]-feet[0])>=std::abs(target[2]-feet[2])?P{target[0]>feet[0]?1:-1,0,0}:P{0,0,target[2]>feet[2]?1:-1};P next=add(feet,v),floor=add(next,{0,-1,0});
    std::vector<P> probes;faceProbes(probes,{next,add(next,{0,1,0})});observe(probes);
    if(!allowOpenSpace&&!recordedPassage(next)&&exposedAhead(next,v))throw Failure("open_space_ahead","新开挖位置侧面连通到未确认的开放空间，记录边界并保留退路",{{"pos",jp(next)}});
    const std::vector<P> passage={add(next,{0,1,0}),next};
    if(!stand(next)){
      for(P cell:passage){auto b=block(cell);if(!air(b)&&(!terrain(b)||important(b)))throw Failure("unsafe_navigation","通道有非天然障碍，停止施工");}
      if(!support(block(floor)))place(floor,material.empty()?filler():material);
      clearMiningFace(passage);
      safeStand(next);
    }
    // Construction is necessarily cellwise. Batch movement across each newly
    // built straight stretch where reach allows; never fake long-reach digging.
    feet=rawMove(next,true,feet);
    if(sweep)mineExposed(next,scanOpenFaces(*this,passage,next),nullptr,ironWork);
  }
}
P Engine::navigate(P goal,bool construct,bool manualWalk){
  auto s=status();P start=point(s["pos"]);std::vector<P> recorded{start};
  // In an enclosed underground route, settle height before horizontal work.
  if(construct&&std::abs(start[1]-goal[1])>1&&!air(block(add(start,{0,4,0})))){
    while(start[1]!=goal[1]){P v=std::abs(goal[0]-start[0])>=std::abs(goal[2]-start[2])?P{goal[0]>=start[0]?1:-1,0,0}:P{0,0,goal[2]>=start[2]?1:-1};staircase(goal[1]>start[1],std::min(2,std::abs(goal[1]-start[1])),v);start=point(status()["pos"]);recorded.push_back(start);}
  }
  while(start!=goal){
    if(manualWalk&&std::hypot(double(goal[0]-start[0]),double(goal[2]-start[2]))<=24){
      goal=resolveWalkLanding(goal);
      safeStand(goal);
      manualWalk=false;
      if(start==goal)break;
    }
    const P segmentStart=start;
    double dis=distance(start,goal);P wanted;
    for(int i=0;i<3;i++)wanted[i]=(int)std::lround(start[i]+(goal[i]-start[i])*std::min(1.0,9.0/dis));
    if(dis<=9.5)wanted=goal;
    while(distance(start,wanted)>10){for(int i=0;i<3;i++)if(wanted[i]!=start[i]){wanted[i]+=wanted[i]>start[i]?-1:1;break;}}
    // Equivalent destinations stay near the 10-block end point, not the bot.
    std::vector<P> candidates{wanted};for(int radius=1;radius<=2;radius++)for(int dy:{0,1,-1})for(auto v:dirs)candidates.push_back(add(wanted,{v[0]*radius,dy,v[2]*radius}));
    std::stable_sort(candidates.begin(),candidates.end(),[&](P a,P b){if(a==wanted)return b!=wanted;if(b==wanted)return false;auto score=[&](P p){return std::abs(p[1]-wanted[1])*4+std::abs(distance(start,p)-9.0);};return score(a)<score(b);});
    std::vector<P> landing;for(P p:candidates)if(distance(start,p)<=9.5&&distance(p,goal)<dis){landing.push_back(add(p,{0,-1,0}));landing.push_back(p);landing.push_back(add(p,{0,1,0}));}observe(landing);
    bool moved=false;P chosen=wanted;
    int attempts=0;
    for(P p:candidates){
      if(distance(start,p)>9.5||distance(p,goal)>=distance(start,goal)||!stand(p))continue;
      if(attempts++>=3)break;
      if(attempts==1)chosen=p;
      try{start=rawMove(p,true,start);moved=true;break;}
      catch(const Failure& e){
        if(e.code!="path_not_found"&&e.code!="navigation_failed"&&e.code!="unreachable"&&e.code!="stalled"&&e.code!="no_path")throw;
        P actual=point(status()["pos"]);
        if(distance(actual,goal)<dis){start=actual;moved=true;break;}
        if(actual!=start)throw Failure("navigation_failed","寻路偏离目标，已保留实际落点",{{"pos",jp(actual)},{"target",jp(goal)}});
      }
    }
    if(!moved){
      if(construct){if(goal[1]!=start[1]){P v=std::abs(goal[0]-start[0])>=std::abs(goal[2]-start[2])?P{goal[0]>=start[0]?1:-1,0,0}:P{0,0,goal[2]>=start[2]?1:-1};staircase(goal[1]>start[1],std::min(2,std::abs(goal[1]-start[1])),v);}else corridor(wanted);}
      else {auto path=localPath(start,chosen);if(path.empty())throw Failure("path_not_found","中距移动无合法路线，需改变路线或允许最小施工",{{"target",jp(goal)},{"segment",jp(wanted)}});for(size_t i=0;i<path.size();){size_t j=i;while(j+1<path.size()&&distance(start,path[j+1])<=9.5)j++;start=rawMove(path[j],true,start);i=j+1;}}
    }
    // Construction fallbacks do not return a coordinate. They are rare and
    // may query status once; ordinary API movement stays on the response path.
    if(!moved&&construct)start=point(status()["pos"]);
    if(start==segmentStart&&!moved)throw Failure("no_progress","路径施工没有实际位移");
    if(distance(recorded.back(),start)>=5||start==goal)recorded.push_back(start);
  }
  if(!manualPortalLanding){
    J route=J::array();for(auto p:recorded)route.push_back(jp(p));state["routes"][dimension+":"+jp(recorded.front()).dump()+"=>"+jp(goal).dump()]={{"points",route},{"dimension",dimension},{"verifiedAt",wallms()}};save();
  }
  return goal;
}
void Engine::staircase(bool up,int steps,P v,std::string material,bool allowOpenSpace,int ironTarget,std::optional<int> targetY,bool reuse){
  if(std::abs(v[0])+std::abs(v[2])!=1||v[1]!=0||steps<1||steps>64)throw Failure("bad_args","阶梯需水平轴方向与1到64级数量");
  const P requestedDirection=v;
  P feet=point(status()["pos"]);
  if(targetY){
    if(*targetY< -64||*targetY>320)throw Failure("bad_args","targetY 超出主世界高度");
    steps=std::min(steps,(up?1:-1)*(*targetY-feet[1]));
    if(steps<=0)return;
  }
  if(ironTarget>0){
    auto inv=inventory();
    if(count(inv,"raw_iron")>=ironTarget||count(inv,"iron_pickaxe")+count(inv,"diamond_pickaxe")+count(inv,"netherite_pickaxe")>0)return;
  }
  const bool caveMode=!exploringCave&&hasCaveArmor(inventory());
  if(caveMode&&state.contains("constructionCaveDetour")&&state["constructionCaveDetour"].is_object()&&state["constructionCaveDetour"].value("active",false))exploreMiningCave(point(state["constructionCaveDetour"]["checkpoint"]),state["constructionCaveDetour"],up?"staircase_up":"staircase_down");
  feet=point(status()["pos"]);
  if(targetY){
    steps=std::min(steps,(up?1:-1)*(*targetY-feet[1]));
    if(steps<=0)return;
  }
  auto& stepsByDimension=state["stairSteps"][dimension];
  if(!stepsByDimension.is_object())stepsByDimension=J::object();
  if(reuse){
    // Reuse a continuous recorded staircase one step at a time. The old
    // implementation selected one nearby edge, then immediately opened a
    // fresh stair for the remaining height, which made existing shafts look
    // disposable. Recursing for a single verified edge keeps all of the
    // normal safety checks while following the remembered chain.
    int reused=0;
    while(reused<steps){
      std::vector<std::pair<P,P>> entries;
      for(const auto& edge:stepsByDimension){
        P low=point(edge.at("low")),high=point(edge.at("high"));
        if(high[1]-low[1]!=1||std::abs(high[0]-low[0])+std::abs(high[2]-low[2])!=1)continue;
        P entry=up?low:high,exit=up?high:low;
        // After the first edge, only continue from the exact previous exit.
        // A nearby edge at the same height may belong to another staircase
        // branch and would reverse the heading halfway through a route.
        const bool continuous = reused > 0 ? entry == feet : distance(entry,feet) <= 12;
        if(entry[1]==feet[1]&&continuous)entries.emplace_back(entry,exit);
      }
      std::stable_sort(entries.begin(),entries.end(),[&](const auto& a,const auto& b){
        const bool aExact=a.first==feet,bExact=b.first==feet;
        if(aExact!=bExact)return aExact;
        const int aAlignment=(a.second[0]-a.first[0])*requestedDirection[0]+(a.second[2]-a.first[2])*requestedDirection[2];
        const int bAlignment=(b.second[0]-b.first[0])*requestedDirection[0]+(b.second[2]-b.first[2])*requestedDirection[2];
        if(aAlignment!=bAlignment)return aAlignment>bAlignment;
        return distance(a.first,feet)<distance(b.first,feet);
      });
      bool advanced=false;
      for(const auto& [entry,exit]:entries){
        if(!stand(entry)||!stand(exit)||!passable(block(add(entry,{0,2,0})))||!passable(block(add(exit,{0,2,0})))||trialChamberMarker(exit))continue;
        try{if(feet!=entry)navigate(entry,false);}
        catch(const Failure& e){
          if(e.code!="path_not_found"&&e.code!="navigation_failed"&&e.code!="unreachable"&&e.code!="no_path"&&e.code!="stalled")throw;
          if(point(status()["pos"])!=feet)throw;
          continue;
        }
        feet=entry;v={exit[0]-entry[0],0,exit[2]-entry[2]};
        progress("staircase_reuse",{{"entry",jp(entry)},{"exit",jp(exit)}});
        staircase(up,1,v,material,allowOpenSpace,ironTarget,targetY,false);
        feet=point(status()["pos"]);reused++;advanced=true;break;
      }
      if(!advanced)break;
      if(targetY&&((up&&feet[1]>=*targetY)||(!up&&feet[1]<=*targetY)))break;
    }
    steps-=reused;
    if(steps<=0)return;
  }
  P start=feet;
  int oresCollected=0,backfilled=0;
  int waterAscents=0;
  const auto headingsFor=[&](P heading){
    return std::array<P,4>{heading,P{-heading[2],0,heading[0]},P{heading[2],0,-heading[0]},P{-heading[0],0,-heading[2]}};
  };
  const auto walkStep=[&](P destination,P origin){
    try{return rawMove(destination,up);}
    catch(const Failure& e){
      if(up||(e.code!="path_not_found"&&e.code!="navigation_failed")||destination[1]!=origin[1]-1||distance(destination,origin)>1.5)throw;
      auto current=status();
      if(point(current["pos"])!=origin||current.value("in_water",false)||!current.value("on_ground",false))throw;
      observe({add(destination,{0,-1,0}),destination,add(destination,{0,1,0}),add(origin,{0,2,0})},true);
      if(!stand(destination)||!passable(block(add(origin,{0,2,0}))))throw;
      const double dx=destination[0]+0.5-current["pos"][0].get<double>();
      const double dz=destination[2]+0.5-current["pos"][2].get<double>();
      api("control",{{"forward",true},{"yaw",std::atan2(-dx,-dz)},{"ms",std::clamp(int(std::hypot(dx,dz)*235),150,360)}});
      const P arrived=point(status()["pos"]);
      if(arrived!=destination)throw;
      progress("stair_step_control",{{"pos",jp(arrived)}});
      return arrived;
    }
  };
  const auto bypassLooseRoof=[&](){
    const P left={-v[2],0,v[0]},right={v[2],0,-v[0]},back={-v[0],0,-v[2]};
    for(P side:{left,right,v,back}){
      const P landing=add(feet,side),roof=add(landing,{0,2,0});
      observe({add(landing,{0,-1,0}),landing,add(landing,{0,1,0}),roof},true);
      if(!stand(landing)||trialChamberMarker(landing))continue;
      for(P heading:{v,left,right,back}){
        const P target=add(landing,{heading[0],-1,heading[2]});
        if(add(target,{0,1,0})==feet)continue;
        const P floor=add(target,{0,-1,0});
        const std::array<P,4> cuts={roof,add(target,{0,2,0}),add(target,{0,1,0}),target};
        std::vector<P> probes{floor};
        for(P cut:cuts){
          probes.push_back(cut);
          probes.push_back(add(cut,{0,1,0}));
          for(P offset:dirs)probes.push_back(add(cut,offset));
        }
        observe(probes);
        if(!support(block(floor))||trialChamberMarker(target))continue;
        bool needsDig=false;
        bool safe=true;
        for(P cut:cuts){
          const auto obstacle=block(cut);
          if(passable(obstacle))continue;
          needsDig=true;
          const auto above=block(add(cut,{0,1,0}));
          if(!terrain(obstacle)||important(obstacle)||protectedAt(cut)||!obstacle.value("diggable",true)||
             name(above).empty()||name(above)=="void_air"||liquid(above)||falling(above)){
            safe=false;break;
          }
          for(P offset:dirs){
            const auto neighbor=block(add(cut,offset));
            if(name(neighbor).empty()||liquid(neighbor)){safe=false;break;}
          }
          if(!safe)break;
        }
        if(!safe||(needsDig&&!allowOpenSpace&&exposedAhead(target,heading)))continue;
        const P previous=feet;
        try{feet=rawMove(landing,true);}
        catch(const Failure& e){
          if((e.code!="path_not_found"&&e.code!="navigation_failed")||point(status()["pos"])!=previous)throw;
          break;
        }
        v=heading;start=feet;
        progress("staircase_loose_roof_bypassed",{{"from",jp(previous)},{"pos",jp(feet)},{"target",jp(target)}});
        return true;
      }
    }
    return false;
  };
  if(caveMode)exploreMiningCave(feet,state["constructionCaveDetour"],up?"staircase_up":"staircase_down");
  std::vector<P> harvested;
  bool bypassedRoof=false;
  for(int n=0;n<steps;){
    const P previousStep=feet;
    P next=add(feet,{v[0],up?1:-1,v[2]});P ground=add(next,{0,-1,0});
    if(const auto marker=trialChamberMarker(next)){
      bool rerouted=false;
      for(P heading:{P{-v[2],0,v[0]},P{v[2],0,-v[0]},P{-v[0],0,-v[2]}}){
        const P candidate=add(feet,{heading[0],up?1:-1,heading[2]});
        const P floor=add(candidate,{0,-1,0});
        if(trialChamberMarker(candidate)||!support(block(floor)))continue;
        bool clear=true;
        for(int y=0;y<=2;y++){
          const P cell=add(candidate,{0,y,0});
          const auto b=block(cell);
          if(!passable(b)&&(!terrain(b)||important(b)||protectedAt(cell)||!b.value("diggable",true))){
            clear=false;break;
          }
        }
        if(!clear)continue;
        v=heading;next=candidate;ground=floor;start=feet;rerouted=true;
        progress("staircase_trial_chamber_avoided",{{"marker",jp(*marker)},{"direction",jp(v)},{"target",jp(next)}});
        break;
      }
      if(!rerouted)throw Failure("trial_chamber_boundary","临近试炼大厅，当前落点没有可用的替代阶梯方向",{{"pos",jp(next)},{"marker",jp(*marker)}});
    }
    if(up&&material.empty()&&!support(block(ground,true))){
      const std::array<P,4> candidates={v,P{-v[2],0,v[0]},P{v[2],0,-v[0]},P{-v[0],0,-v[2]}};
      for(P heading:candidates){
        P candidate=add(feet,{heading[0],1,heading[2]}),candidateGround=add(candidate,{0,-1,0});
        std::vector<P> candidateClear={add(feet,{0,2,0}),candidate,add(candidate,{0,1,0}),add(candidate,{0,2,0})};
        std::vector<P> candidateChecks=candidateClear;candidateChecks.push_back(candidateGround);observe(candidateChecks,true);
        if(!support(block(candidateGround))||trialChamberMarker(candidate))continue;
        bool safe=true;
        for(P cell:candidateClear){
          auto obstacle=block(cell);
          if(!air(obstacle)&&(important(obstacle)||liquid(obstacle)||!terrain(obstacle)||!obstacle.value("diggable",true)||protectedAt(cell))){safe=false;break;}
        }
        if(!safe)continue;
        v=heading;next=candidate;ground=candidateGround;start=feet;
        progress("staircase_up_turn",{{"direction",jp(v)},{"pos",jp(feet)},{"message","原方向无自然台阶，已改沿有支撑的地形上挖"}});
        break;
      }
    }
    std::vector<P> clear{add(feet,{0,2,0})};for(int dy=2;dy>=0;dy--)clear.push_back(add(next,{0,dy,0}));
    // The structure check just observed part of this landing. Mutations
    // invalidate the cache, so only missing probes need a second request.
    std::vector<P> landing{ground};faceProbes(landing,clear);observe(landing);
    const auto headingCandidates=headingsFor(v);
    const auto containsLiquid=[&](const std::vector<P>& cells){
      return std::any_of(cells.begin(),cells.end(),[&](P q){return liquid(block(q));});
    };
    const auto touchesLiquid=[&](const std::vector<P>& cells){
      std::vector<P> sides;
      for(P cell:cells)for(P offset:dirs)sides.push_back(add(cell,offset));
      observe(sides);
      return containsLiquid(cells)||std::any_of(cells.begin(),cells.end(),[&](P q){
        return std::any_of(dirs.begin(),dirs.end(),[&](P offset){return liquid(block(add(q,offset)));});
      });
    };
    if(touchesLiquid(clear)||liquid(block(ground))){
      bool rerouted=false;
      for(P heading:headingCandidates){
        P candidate=add(feet,{heading[0],up?1:-1,heading[2]}),candidateGround=add(candidate,{0,-1,0});
        std::vector<P> candidateClear{add(feet,{0,2,0})};
        for(int dy=2;dy>=0;dy--)candidateClear.push_back(add(candidate,{0,dy,0}));
        observe(candidateClear,true);observe({candidateGround},true);
        if(touchesLiquid(candidateClear)||liquid(block(candidateGround))||!support(block(candidateGround))||trialChamberMarker(candidate))continue;
        v=heading;next=candidate;ground=candidateGround;clear=std::move(candidateClear);rerouted=true;
        progress(up?"staircase_up_water_turn":"staircase_down_water_turn",{{"direction",jp(v)}, {"pos",jp(feet)}, {"message","前方遇水，已切换到干燥方向"}});
        break;
      }
      if(!rerouted){
        if(up||waterAscents>=4)throw Failure("water_blocked","四个方向均被液体阻断，无法继续建立安全阶梯",{{"pos",jp(feet)}, {"direction",jp(v)}});
        bool climbed=false;P retryDirection=v;
        for(P heading:{headingCandidates[1],headingCandidates[2],headingCandidates[3]}){
          try{
            staircase(true,1,heading,material,allowOpenSpace,0,std::nullopt,false);
            climbed=true;retryDirection=heading;break;
          }catch(const Failure& e){
            if(e.code!="unsafe_navigation"&&e.code!="unsafe_excavation"&&e.code!="water_blocked"&&e.code!="natural_ascent_blocked"&&e.code!="open_space_ahead"&&e.code!="path_not_found"&&e.code!="navigation_failed")throw;
          }
        }
        if(!climbed)throw Failure("water_blocked","四个方向均被液体阻断，且无法安全上行换向",{{"pos",jp(feet)}, {"direction",jp(v)}});
        waterAscents++;feet=point(status()["pos"]);start=feet;v=retryDirection;bypassedRoof=false;
        progress("staircase_water_ascend",{{"pos",jp(feet)}, {"direction",jp(v)}, {"message","四向遇水，先上行再换向重试"}});
        continue;
      }
    }
    if(!up&&std::any_of(clear.begin(),clear.end(),[&](P q){const auto n=name(block(q));return ends(n,"_ore")||n=="obsidian";})){
      const auto currentInventory=inventory();
      bool hasPickaxe=false;
      for(const auto* item:{"wooden_pickaxe","golden_pickaxe","stone_pickaxe","copper_pickaxe","iron_pickaxe","diamond_pickaxe","netherite_pickaxe"})if(count(currentInventory,item)>0){hasPickaxe=true;break;}
      const bool blockedByUnmineableOre=!hasPickaxe&&std::any_of(clear.begin(),clear.end(),[&](P q){auto b=block(q);return ends(name(b),"_ore")||name(b)=="obsidian";});
      if(blockedByUnmineableOre){
        const std::array<P,4> candidates={v,P{-v[2],0,v[0]},P{v[2],0,-v[0]},P{-v[0],0,-v[2]}};bool rerouted=false;
        for(P heading:candidates){
          P candidate=add(feet,{heading[0],-1,heading[2]}),candidateGround=add(candidate,{0,-1,0});
          std::vector<P> candidateClear={add(feet,{0,2,0}),add(candidate,{0,2,0}),add(candidate,{0,1,0}),candidate};
          std::vector<P> candidateChecks=candidateClear;candidateChecks.push_back(candidateGround);observe(candidateChecks,true);
          if(!support(block(candidateGround))||trialChamberMarker(candidate))continue;bool safe=true;
          for(P cell:candidateClear){auto obstacle=block(cell);if(air(obstacle))continue;auto obstacleName=name(obstacle);if(important(obstacle)||liquid(obstacle)||!terrain(obstacle)||!obstacle.value("diggable",true)||protectedAt(cell)||ends(obstacleName,"_ore")||obstacleName=="obsidian"){safe=false;break;}}
          if(!safe)continue;v=heading;next=candidate;ground=candidateGround;clear=std::move(candidateClear);rerouted=true;
          progress("staircase_down_turn",{{"direction",jp(v)},{"pos",jp(feet)},{"message","前方矿物缺少合适镐，沿有支撑的邻近方位继续下行"}});
          break;
        }
        if(!rerouted)throw Failure("ore_blocks_descent","当前楼梯被无法徒手采集的矿物挡住，邻近方位也没有安全落脚点",{{"pos",jp(feet)}});
      }
    }
    bool existing=support(block(ground));for(P q:clear)if(!passable(block(q)))existing=false;
    if(!allowOpenSpace&&!recordedPassage(next)&&exposedAhead(next,v)){
      bool turned=false;
      for(P heading:{P{-v[2],0,v[0]},P{v[2],0,-v[0]}}){
        P candidate=add(feet,{heading[0],up?1:-1,heading[2]});
        auto floor=add(candidate,{0,-1,0});
        std::vector<P> cuts={add(feet,{0,2,0}),add(candidate,{0,2,0}),add(candidate,{0,1,0}),candidate};
        if(!support(block(floor))||touchesLiquid(cuts)||trialChamberMarker(candidate)||exposedAhead(candidate,heading))continue;
        v=heading;next=candidate;ground=floor;clear=std::move(cuts);start=feet;
        existing=std::all_of(clear.begin(),clear.end(),[&](P q){return passable(block(q));});
        turned=true;progress("staircase_cave_turn",{{"direction",jp(v)},{"target",jp(next)}});break;
      }
      if(!turned)throw Failure("open_space_ahead","阶梯正面及两侧均没有安全的封闭路线",{{"pos",jp(next)},{"direction",jp(v)}});
    }

    // Existing stairs are traversed in medium legs (six steps ~= 8.5 blocks),
    // with the same ore sweeps at both ends as freshly excavated stairs.
    if(existing){
      int leg=1;std::vector<P> ahead;
      for(int i=2;i<=std::min(6,steps-n);i++){P q=add(feet,{v[0]*i,(up?1:-1)*i,v[2]*i});for(int y=-1;y<=2;y++)ahead.push_back(add(q,{0,y,0}));}observe(ahead,true);
      for(int i=2;i<=std::min(6,steps-n);i++){P q=add(feet,{v[0]*i,(up?1:-1)*i,v[2]*i});if(!stand(q)||!air(block(add(q,{0,2,0})))||trialChamberMarker(q)||((!allowOpenSpace||caveMode)&&!recordedPassage(q)))break;leg=i;}
      for(int i=2;i<=leg;i++){
        P landing=add(feet,{v[0]*i,(up?1:-1)*i,v[2]*i});
        for(int y=0;y<=2;y++)clear.push_back(add(landing,{0,y,0}));
      }
      next=add(feet,{v[0]*leg,(up?1:-1)*leg,v[2]*leg});feet=walkStep(next,feet);n+=leg-1;
    }else{
    for(P p:clear){
      const auto b=block(p);
      const bool removable=terrain(b)||ends(name(b),"_log")||ends(name(b),"_leaves");
      if(!passable(b)&&(!removable||important(b)||!b.value("diggable",true)||protectedAt(p)))
        throw Failure("unsafe_navigation","阶梯净空无法安全清理",{{"pos",jp(p)},{"block",b}});
    }
    if(up&&!support(block(ground,true))){
      if(protectedAt(ground)||!air(block(ground)))
        throw Failure("unsafe_navigation","上行台阶的垫块位置不可放置",{{"pos",jp(ground)}});
      place(ground,material.empty()?filler():material);
    }
    // Ordinary rubble is picked up while walking the new stair. API collect
    // performs its own pathfinding and can leave this step before it is ready.
    try{
      clearMiningFace(clear);
    }catch(const Failure& e){
      if(up||bypassedRoof||e.code!="falling_block_risk"||
         e.details.value("pos",J())!=jp(add(feet,{0,2,0}))||!bypassLooseRoof())throw;
      bypassedRoof=true;
      continue;
    }
    feet=walkStep(next,feet);
    }
    const int confirmedSteps=std::abs(feet[1]-previousStep[1]);
    for(int i=0;i<confirmedSteps;i++){
      const P a=add(previousStep,{v[0]*i,(up?1:-1)*i,v[2]*i});
      const P b=add(a,{v[0],up?1:-1,v[2]});
      const P low=up?a:b,high=up?b:a;
      const auto key=jp(low).dump()+":"+jp(high).dump();
      if(!stepsByDimension.contains(key)&&stepsByDimension.size()>=2048)stepsByDimension.erase(stepsByDimension.begin());
      stepsByDimension[key]={{"low",jp(low)},{"high",jp(high)}};
    }
    save();
    bypassedRoof=false;
    mineExposed(feet,scanOpenFaces(*this,clear,feet),&harvested,ironTarget>0);
    oresCollected+=harvested.size();
    std::sort(harvested.begin(),harvested.end(),[&](P a,P b){return distance(a,feet)>distance(b,feet);});
    for(P q:harvested){
      const int along=(q[0]-start[0])*v[0]+(q[2]-start[2])*v[2];
      const bool onAxis=(q[0]-start[0])*v[2]-(q[2]-start[2])*v[0]==0;
      const int walkingY=start[1]+(up?along:-along);
      if(onAxis&&along>=0&&along<=steps&&q[1]>=walkingY&&q[1]<=walkingY+2)continue;
      if(protectedAt(q)||distance(q,feet)>4.5||!air(block(q,true)))continue;
      try{place(q,material.empty()?filler():material);backfilled++;}
      catch(const Failure&e){if(e.code=="dead"||e.code=="survival_priority"||e.code=="cancelled")throw;progress("stair_backfill_pending",{{"pos",jp(q)},{"code",e.code}});}
    }
    if(!harvested.empty())restoreMiningPosition(feet);
    if(caveMode)exploreMiningCave(feet,state["constructionCaveDetour"],up?"staircase_up":"staircase_down");
    progress(up?"staircase_up":"staircase_down",{{"completed",n+1},{"total",steps},{"pos",jp(feet)},{"oresCollected",oresCollected},{"backfilled",backfilled}});
    if(ironTarget>0&&count(inventory(),"raw_iron")>=ironTarget)break;
    harvested.clear();
    ++n;
  }
}
void Engine::bridge(P goal,std::string material){P feet=point(status()["pos"]);if(feet[1]!=goal[1])throw Failure("bad_args","水平搭路的目标须同高");api("posture",{{"sneak",true}});try{corridor(goal,material,true);}catch(...){try{api("posture",J::object());}catch(...){}throw;}api("posture",J::object());}
void Engine::pillar(int height,std::string material){
  if(height<1||height>32)throw Failure("bad_args","垫高范围1到32");
  for(int i=0;i<height;i++){
    auto before=status();P feet=point(before["pos"]);safeStand(feet);
    if(!air(block(add(feet,{0,2,0}),true)))throw Failure("no_headroom","垫高需要脚部到头顶三格净空");
    auto item=material.empty()?filler():material;if(count(inventory(),item)<1)throw Failure("missing_item","垫高材料不足");
    try{
      if(before.value("supports_jump_place",false)){
        try{api("place",{{"item",item},{"pos",jp(feet)},{"jump",true}});}
        catch(const Failure& first){
          static const std::set<std::string> retryable={"no_progress","place_failed","blocked_by_self","place_not_applied"};
          if(!retryable.count(first.code))throw;
          if(name(block(feet,true))!=item){
            auto current=status();
            if(current["pos"][1].get<double>()<feet[1]+.9){
              api("control",{{"jump",true},{"ms",300}});
              current=status();
            }
            if(current["pos"][1].get<double>()<feet[1]+.9)throw;
            if(name(block(feet,true))!=item)api("place",{{"item",item},{"pos",jp(feet)}});
          }
        }
      }else{
        api("control",{{"jump",true},{"ms",300}});
        if(status()["pos"][1].get<double>()<feet[1]+0.9)throw Failure("no_progress","跳跃高度不足");
        api("place",{{"item",item},{"pos",jp(feet)}});
      }
    }catch(const Failure& e){
      static const std::set<std::string> uncertain={"no_progress","place_failed","blocked_by_self","place_not_applied"};
      if(!uncertain.count(e.code)||name(block(feet,true))!=item)throw;
    }
    if(name(block(feet,true))!=item)throw Failure("place_not_applied","跳跃放置后垫块未被确认");
    P actual=point(status()["pos"]);
    if(actual!=add(feet,{0,1,0})||!stand(actual))
      throw Failure("navigation_failed","跳跃放置后未站稳在新垫块上",{{"before",jp(feet)},{"actual",jp(actual)}});
    progress("pillar",{{"completed",i+1},{"total",height},{"pos",jp(actual)}});
  }
}
void Engine::restoreMiningPosition(P work){
  P feet=point(status()["pos"]),floor=add(work,{0,-1,0});
  if(distance(feet,work)<=4.5&&air(block(work,true))&&air(block(add(work,{0,1,0}),true))){
    // Incidental ore can be the old route floor. Restore it rather than
    // repeatedly searching for a path to an unsupported air cell above us.
    if(feet[0]==work[0]&&feet[2]==work[2]&&feet[1]<work[1]&&work[1]-feet[1]<=3){
      const int levels=work[1]-feet[1];bool usedRecess=false;
      for(int level=0;level<levels;level++){
        feet=point(status()["pos"]);P raised=add(feet,{0,1,0});
        try{pillar(1);}
        catch(const Failure& e){
          if(!std::set<std::string>{"no_progress","place_failed","blocked_by_self","place_not_applied","navigation_failed","no_headroom"}.count(e.code))throw;
          P actual=point(status()["pos"]);
          // A delayed reply can report failure after one level has already
          // succeeded. Commit that verified step instead of restarting it.
          if(actual==raised&&support(block(feet,true))&&stand(raised))continue;
          if(actual!=feet||!air(block(feet,true)))throw;
          bool restored=false;
          for(P d:dirs){
            P side=add(feet,d),above=add(side,{0,1,0}),head=add(side,{0,2,0});
            P recorded={side[0],work[1],side[2]};
            if(!recordedPassage(recorded))continue;
            observe({add(side,{0,-1,0}),side,above,head},true);
            if(!support(block(add(side,{0,-1,0}))))continue;
            bool clear=true;std::vector<P> refill;
            for(P q:{head,above,side}){auto b=block(q);if(!air(b)){if(protectedAt(q)||!terrain(b)||important(b)||!b.value("diggable",true)){clear=false;break;}refill.push_back(q);}}
            if(!clear)continue;
            for(P q:refill){tool(false,name(block(q)));dig(q,false,false,false);}
            rawMove(side);place(feet,filler());rawMove(raised);
            // Close the temporary recess from the bottom upwards, after
            // reaching the restored step. Preserve the recorded corridor.
            if(std::find(refill.begin(),refill.end(),side)==refill.end())refill.push_back(side);
            std::sort(refill.begin(),refill.end(),[](P a,P b){return a[1]<b[1];});
            for(P q:refill)if(q[1]<work[1]&&air(block(q,true)))try{place(q,filler());}catch(const Failure& r){if(r.code=="dead"||r.code=="survival_priority"||r.code=="cancelled")throw;progress("mining_floor_refill_warning",{{"pos",jp(q)},{"code",r.code}});}
            progress("mining_floor_restored",{{"returnTo",jp(work)},{"method","side_step"},{"recess",jp(side)},{"step",jp(raised)}});usedRecess=true;restored=true;break;
          }
          if(!restored)throw;
        }
        if(point(status()["pos"])!=raised||!stand(raised))throw Failure("navigation_failed","矿坑回升后落脚未确认",{{"returnTo",jp(work)},{"step",jp(raised)}});
      }
      progress("mining_floor_restored",{{"returnTo",jp(work)},{"method",usedRecess?"recovered_steps":"pillar"},{"levels",levels}});
    }else if(air(block(floor,true))&&floor!=feet&&floor!=add(feet,{0,1,0})){
      place(floor,filler());progress("mining_floor_restored",{{"returnTo",jp(work)},{"pos",jp(floor)},{"method","backfill"}});
    }
  }
  if(point(status()["pos"])!=work)navigate(work,false);
  safeStand(work);
}
// Recover a nearby blocked resource route with a short, same-level passage.
// Inspect the entire passage before changing terrain, then verify each step.
bool Engine::openResourceAccess(P target,bool surfaceOnly){
  requireSafeResourcePosition();
  const P origin=point(status(false)["pos"]);
  if(!stand(origin)||std::abs(target[1]-origin[1])>2)return false;
  struct Step { P feet; bool needsFloor; };
  std::vector<Step> route;
  double best=distance(origin,target);
  const auto carried=inventory();
  std::string material;
  for(const auto* item:{"cobblestone","cobbled_deepslate","dirt","netherrack"}){
    if(count(carried,item)>0){material=item;break;}
  }
  const int available=material.empty()?0:count(carried,material);
  auto wet=[](const J& cell){
    const auto properties=cell.value("properties",J::object());
    const auto waterlogged=properties.value("waterlogged",J(false));
    return liquid(cell)||waterlogged==true||waterlogged=="true";
  };
  auto canCut=[&](P pos,const J& cell){
    if(wet(cell))return false;
    if(passable(cell))return true;
    if((!terrain(cell)&&!(surfaceOnly&&ends(name(cell),"_leaves")))||important(cell)||falling(cell)||
       ends(name(cell),"_ore")||!cell.value("diggable",true))return false;
    std::vector<P> boundary{add(pos,{0,1,0})};
    for(P side:dirs)boundary.push_back(add(pos,side));
    observe(boundary,true);
    for(P neighbor:boundary){
      auto blockAtBoundary=block(neighbor);
      if(name(blockAtBoundary).empty()||name(blockAtBoundary)=="void_air"||
         wet(blockAtBoundary)||falling(blockAtBoundary))return false;
    }
    return true;
  };
  for(P direction:dirs){
    // Along a straight ray, distance cannot improve after a first step away.
    if(distance(add(origin,direction),target)>=distance(origin,target))continue;
    std::vector<Step> candidate;
    int supportsNeeded=0;
    for(int length=1;length<=4;length++){
      const P feet=add(origin,{direction[0]*length,0,direction[2]*length});
      const P head=add(feet,{0,1,0}),floor=add(feet,{0,-1,0}),below=add(floor,{0,-1,0});
      observe({feet,head,floor,below});
      if(feet==target||head==target||floor==target||protectedAt(feet)||protectedAt(head)||
         protectedAt(floor)||trialChamberMarker(feet)||!canCut(feet,block(feet))||
         !canCut(head,block(head))||(surfaceOnly&&!treeSurfaceColumn(feet,2)))break;
      if(wet(block(floor))||(groundWoodHarvest&&(ends(name(block(floor)),"_log")||ends(name(block(floor)),"_leaves"))))break;
      const bool needsFloor=!support(block(floor));
      if(needsFloor&&(!air(block(floor))||!support(block(below))||++supportsNeeded>available))break;
      candidate.push_back({feet,needsFloor});
      const double remaining=distance(feet,target);
      if(remaining<best){route=candidate;best=remaining;}
      if(remaining<=1.0)break;
    }
  }
  if(route.empty())return false;
  progress("resource_access",{{"target",jp(target)},{"from",jp(origin)},{"steps",route.size()}});
  for(const Step& step:route){
    requireSafeResourcePosition();
    const P head=add(step.feet,{0,1,0}),floor=add(step.feet,{0,-1,0});
    observe({step.feet,head,floor,add(floor,{0,-1,0})},true);
    if(trialChamberMarker(step.feet))
      throw Failure("unsafe_navigation","资源通道附近出现试炼结构",{{"pos",jp(step.feet)}});
    if(wet(block(floor))||!canCut(step.feet,block(step.feet))||!canCut(head,block(head)))
      throw Failure("unsafe_navigation","资源通道净空发生变化",{{"pos",jp(step.feet)}});
    if(!support(block(floor))){
      if(!step.needsFloor||!air(block(floor))||!support(block(add(floor,{0,-1,0}))))
        throw Failure("unsafe_navigation","资源通道支撑发生变化",{{"pos",jp(floor)}});
      place(floor,material);
    }
    for(P cell:{head,step.feet}){
      const auto obstacle=block(cell,true);
      if(passable(obstacle))continue;
      if(!canCut(cell,obstacle))throw Failure("unsafe_navigation","资源通道净空发生变化",{{"pos",jp(cell)}});
      tool(false,name(obstacle));
      dig(cell,false,false,false);
    }
    rawMove(step.feet);
  }
  return true;
}

// A harvest stand shares a face with the target at foot or head level.
void Engine::approachHarvest(P target,bool surfaceOnly){
  auto adjacent=[&](P feet){
    if(add(feet,{0,-1,0})==target)return false;
    return distance(feet,target)<=1.0||distance(add(feet,{0,1,0}),target)<=1.0;
  };
  for(int attempt=0;attempt<8;attempt++){
    const P feet=point(status()["pos"]);
    if(adjacent(feet))return;
    if((state["treePillar"].is_object()&&state["treePillar"].value("active",false))||
       (state["oreScaffold"].is_object()&&state["oreScaffold"].value("active",false)))
      throw Failure("out_of_reach","垫柱上未贴近目标，需调整站位",{{"target",jp(target)}});
    std::vector<P> stands;
    for(P side:dirs)for(int dy:{0,-1})stands.push_back(add(add(target,side),{0,dy,0}));
    stands.push_back(add(target,{0,-2,0}));
    std::stable_sort(stands.begin(),stands.end(),[&](P a,P b){return distance(feet,a)<distance(feet,b);});
    std::vector<P> checks;
    for(P q:stands)for(int dy:{-1,0,1})checks.push_back(add(q,{0,dy,0}));
    observe(checks,true);
    for(P q:stands){
      if(!stand(q)||(surfaceOnly&&!treeSurfaceColumn(q,2)))continue;
      try{navigate(q,false);if(adjacent(point(status()["pos"])))return;}
      catch(const Failure& e){
        if(!std::set<std::string>{"path_not_found","navigation_failed","unreachable","no_path","stalled","no_progress"}.count(e.code))throw;
      }
    }
    const P before=point(status()["pos"]);
    if(!openResourceAccess(target,surfaceOnly)||distance(point(status()["pos"]),target)>=distance(before,target))break;
  }
  throw Failure("unreachable","没有可贴近资源的安全落脚点",{{"target",jp(target)}});
}
void Engine::approach(P p,bool localOnly,bool surfaceOnly,bool resourceAccess){
  auto s=status();P feet=point(s["pos"]);if(distance(feet,p)<=2.8)return;
  std::vector<int> heights={p[1],p[1]+1,p[1]-1};
  if(surfaceOnly)for(int offset:{0,1,-1,2,-2})heights.push_back(feet[1]+offset);
  std::sort(heights.begin(),heights.end(),[&](int a,int b){return std::abs(a-feet[1])<std::abs(b-feet[1]);});
  heights.erase(std::unique(heights.begin(),heights.end()),heights.end());
  std::vector<P> candidates;
  for(int radius:{1,2})for(int y:heights)for(auto v:dirs)candidates.push_back({p[0]+v[0]*radius,y,p[2]+v[2]*radius});
  std::stable_sort(candidates.begin(),candidates.end(),[&](P a,P b){return std::abs(a[1]-feet[1])<std::abs(b[1]-feet[1])||(std::abs(a[1]-feet[1])==std::abs(b[1]-feet[1])&&distance(a,feet)<distance(b,feet));});
  if(localOnly){
    std::vector<P> observations;
    for(P q:candidates)if(distance(q,feet)<=8.5){
      observations.push_back(add(q,{0,-1,0}));
      observations.push_back(q);
      observations.push_back(add(q,{0,1,0}));
    }
    observe(observations);
  }
  J failures=J::array();
  for(P q:candidates){
    if(localOnly&&distance(q,feet)>8.5)continue;
    if((localOnly||resourceAccess)&&failures.size()>=3)break;
    if(!stand(q)||(surfaceOnly&&!treeSurfaceColumn(q,2)))continue;
    try{if(localOnly)rawMove(q);else navigate(q,false);return;}
    catch(const Failure&e){
      if(!std::set<std::string>{"path_not_found","navigation_failed","unreachable","no_path","stalled","unsafe_navigation","no_progress"}.count(e.code))throw;
      failures.push_back({{"pos",jp(q)},{"code",e.code}});
      progress("approach_alternative",{{"target",jp(p)},{"failedLanding",jp(q)},{"code",e.code}});
      if(localOnly)feet=point(status()["pos"]);
    }
  }
  if(resourceAccess&&openResourceAccess(p,surfaceOnly))return;
  throw Failure("unreachable","目标旁没有可达交互位置；已尝试同层优先的替代落点",{{"target",jp(p)},{"attempts",failures}});
}
bool Engine::exploreResourceGround(P origin,std::set<P>& visited,bool surfaceOnly){
  const P feet=point(status()["pos"]);
  std::vector<P> candidates, observations;
  for(int radius:{8,4,2})for(P heading:dirs)for(int height:{0,1,-1,2,-2}){
    P q=add(feet,{heading[0]*radius,height,heading[2]*radius});
    if(visited.count(q)||distance(origin,q)>48)continue;
    candidates.push_back(q);
    for(int dy:{-1,0,1})observations.push_back(add(q,{0,dy,0}));
  }
  observe(observations);
  int attempts=0;
  for(P q:candidates){
    if(!stand(q)||(surfaceOnly&&!treeSurfaceColumn(q,2)))continue;
    if(attempts++>=6)break;
    visited.insert(q);
    try{rawMove(q,true,feet);return true;}
    catch(const Failure& e){
      if(!std::set<std::string>{"path_not_found","navigation_failed","unreachable","no_path","stalled"}.count(e.code))throw;
      if(point(status()["pos"])!=feet)return true;
    }
  }
  return false;
}
J Engine::anchor(const J& p){auto s=status();std::string label=p.value("name",std::string());if(label.empty())throw Failure("bad_args","锚点需要名称");P pos=p.contains("pos")?point(p["pos"]):point(s["pos"]);safeStand(pos);state["anchors"][label]={{"pos",jp(pos)},{"dimension",dimension},{"verifiedAt",wallms()}};save();return state["anchors"][label];}
J Engine::route(const J& p){auto s=status();P goal;if(p.contains("to")){std::string to=p["to"];if(!state["anchors"].contains(to))throw Failure("unknown_anchor","未知锚点 "+to);auto a=state["anchors"][to];if(a.value("dimension",std::string())!=dimension)throw Failure("dimension_mismatch","锚点不在当前维度");goal=point(a["pos"]);}else goal=point(p.at("target"));
  // Reuse verified successful medium-range segments, rechecking each landing.
  P start=point(s["pos"]);auto key=dimension+":"+jp(start).dump()+"=>"+jp(goal).dump();bool cached=false;
  if(state["routes"].contains(key)){try{for(auto& pos:state["routes"][key]["points"]){P q=point(pos);P current=point(status()["pos"]);if(q==current)continue;if(distance(current,q)>10.01)throw Failure("route_invalid","缓存段过长");rawMove(q);}cached=true;}catch(const Failure& e){if(e.code=="dead"||e.code=="survival_priority")throw;state["routes"].erase(key);save();}}
  if(!cached)navigate(goal,p.value("construct",false));return {{"reached",true},{"pos",jp(point(status()["pos"]))},{"cached",cached}};
}
}
