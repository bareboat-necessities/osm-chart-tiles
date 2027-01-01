// Copyright (c) 2026 Mikhail Grushinskiy
#include "../generator/hydro_topology.hpp"
#include <set>

int main() {
    GDALAllRegister();
    check(samplingDensity(Json{{"resolutionMetres",463}},4)==240);
    check(samplingDensity(Json{{"sampleDensity",6000}},1)==32);
    check(samplingDensity(Json{{"sampleDensity",6000}},2)==96);
    check(samplingDensity(Json{{"sampleDensity",6000}},3)==240);
    check(samplingDensity(Json{{"sampleDensity",6000}},4)==6000);
    check(samplingDensity(Json{{"detailDensity",1800}},4)==1800);
    check(samplingDensity(Json{{"detailDensity",1734}},4)==1736);
    // Each chart keeps its depths up to the scale where the broader one starts.
    for(unsigned band=1;band<=4;++band) {
        check(osea::bandForScale(displayLimit(band))==band);
        check(band==1 || osea::bandForScale(displayLimit(band)+1)==band-1);
    }
    Block saddle;
    saddle.shapes.push_back({Json{{"layer","DEPARE"}},
        {{{0,0},{10000,0},{5000,5000},{10000,10000},{0,10000},{5000,5000},{0,0}}},true});
    validateTopology(saddle);
    check(saddle.shapes.size()==2);
    for(const auto& shape:saddle.shapes) check(snappedPolygon(shape).IsValid());
    constexpr int n=600;
    Dataset input(GetGDALDriverManager()->GetDriverByName("MEM")->Create("",n,n,1,GDT_Float32,nullptr));
    OGRSpatialReference srs;
    check(srs.importFromEPSG(4326)==OGRERR_NONE);
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    double gt[]{0,1./240,0,2.5,0,-1./240};
    check(input->SetGeoTransform(gt)==CE_None && input->SetSpatialRef(&srs)==CE_None);
    auto band=input->GetRasterBand(1);
    check(band->SetNoDataValue(-99999)==CE_None);
    std::vector<float> data(n*n);
    for(int y=0;y<n;++y) for(int x=0;x<n;++x)
        data[y*n+x]=(x>30 && x<70 && y>350 && y<570) ? -99999.f : -float(y*10);
    check(band->RasterIO(GF_Write,0,0,n,n,data.data(),n,n,GDT_Float32,0,0)==CE_None);
    Json meta={{"source","test"},{"survey","synthetic"},{"units","m"},{"datum","test datum"},
               {"kind","modeled"},{"quality","fixture"},{"restrictions","test only"},{"factor",1},
               {"sign",-1},{"metresPerUnit",0.01},{"noData",-99999},{"bands",Json::array({{}, {}, {40,50}})}};
    Source src{std::move(input),meta,{0,0,2.5,2.5}};
    Box left{0,0,1.25,1.25},right{1.25,0,2.5,1.25};
    auto draw=[&](Box b,bool areas,bool lines) {
        return window(src,b,rectangle(b),3,Json{{"areas",areas},{"contours",lines}});
    };
    Geometry owned;
    auto a=window(src,left,rectangle(left),3,Json{{"areas",true},{"contours",true}},&owned);
    OGRPoint hole(0.2,0.5), validSample(0.5,0.5);
    check(owned && !owned->Intersects(&hole) && owned->Contains(&validSample));
    Geometry fallback(rectangle(left).Difference(owned.get()));
    check(fallback && fallback->Contains(&hole) && !fallback->Intersects(&validSample));
    check(a.points.empty() && a.source.at("datum")=="test datum");
    check(decode(encode(a))==a && encode(a)==encode(draw(left,true,true)));
    // A valid geographic catalog cannot vouch for the contents of the
    // independently downloaded supplement. Bind the block to its header.
    auto sample=a;
    std::string id="ga-perth-2026";
    sample.source["dataset"]=id;
    sample.source["processingSha256"]=std::string(64,'b');
    auto encoded=encode(sample);
    Bytes frame;
    varint(frame,encoded.size());
    frame.insert(frame.end(),encoded.begin(),encoded.end());
    // New grids can change the generator fingerprint on every old frame.
    // Replay only old sources, keeping every other byte significant.
    {
        auto prior=sample;
        prior.source["processingSha256"]=std::string(64,'a');
        Json headers={{id,prior.source}};
        Json updated={{id,sample.source}};
        check(canReplayModels(headers,updated));
        check(!canReplayModels(headers,headers));
        auto changed=updated;
        changed[id]["datum"]="different";
        check(!canReplayModels(headers,changed));
        updated["another-grid"]=sample.source;
        check(canReplayModels(headers,updated));
        updated.erase(id);
        check(!canReplayModels(headers,updated));
        check(encode(previousLayers(frame,headers).at(id))==encode(prior));
        auto mixed=frame;
        auto extra=sample;
        extra.source["dataset"]="another-grid";
        const auto bytes=encode(extra);
        varint(mixed,bytes.size());
        mixed.insert(mixed.end(),bytes.begin(),bytes.end());
        const auto restored=previousLayers(mixed,headers);
        check(restored.size()==1 && encode(restored.at(id))==encode(prior));
        auto rejectReplay=[](const Bytes& pack,const Json& registry) {
            try { previousLayers(pack,registry); }
            catch(const std::exception&) { return; }
            throw std::runtime_error("Invalid previous model replay");
        };
        mixed.pop_back();
        rejectReplay(mixed,headers);
        headers[id]["datum"]="different";
        rejectReplay(frame,headers);
    }
    osea::Catalog catalog;
    catalog.metadata["hydrography"][id]=sample.source;
    auto& tile=catalog.tiles.emplace_back();
    tile.band=3;
    tile.bounds=left;
    tile.depthSource=id;
    tile.depthBytes=frame.size();
    tile.depthSha256=digest(frame);
    const fs::path file=tile.depthSha256+".depth.pack";
    save(file,{reinterpret_cast<const char*>(frame.data()),frame.size()});
    tile.depthFile=file;
    catalog.verifyDepths();
    auto rejects=[&] {
        try { catalog.verifyDepths(); } catch(const std::exception&) { return; }
        throw std::runtime_error("Unbound modeled depth accepted");
    };
    catalog.metadata["hydrography"][id]["datum"]="changed";
    rejects();
    catalog.metadata["hydrography"][id]=sample.source;
    frame.back()^=1;
    save(file,{reinterpret_cast<const char*>(frame.data()),frame.size()});
    rejects();
    fs::remove(file);
    auto seams=[](const Block& b) {
        std::set<Vertex> nodes;
        for(auto& s:b.shapes) if(!s.polygon) for(auto& p:s.paths)
            for(auto v:p) if(v[0]==12500000) nodes.insert(v);
        return nodes;
    };
    check(seams(a).size()==2 && seams(a)==seams(draw(right,false,true)));
    auto polygons=draw(left,true,false),lines=draw(left,false,true);
    check(!polygons.shapes.empty() && lines.shapes.size()>=4);
    check(a.shapes.size()==polygons.shapes.size()+lines.shapes.size());
    for(auto& s:polygons.shapes) check(s.polygon);
    for(auto& s:a.shapes) check(s.attributes.at("SCAMIN")=="700000");
    for(auto& s:lines.shapes) {
        check(!s.polygon);
        for(auto& path:s.paths) for(auto v:path)
            check(v[0]<1400000 || v[0]>2800000);
    }

    // Neighbouring tiles must sample one lattice whatever the source density,
    // or a contour that crosses their edge breaks. Slope the surface both ways.
    {
        Dataset slope(GetGDALDriverManager()->GetDriverByName("MEM")->Create("",n,n,1,GDT_Float32,nullptr));
        check(slope->SetGeoTransform(gt)==CE_None && slope->SetSpatialRef(&srs)==CE_None);
        for(int y=0;y<n;++y) for(int x=0;x<n;++x) data[y*n+x]=-float(x*7+y*10);
        check(slope->GetRasterBand(1)->RasterIO(GF_Write,0,0,n,n,data.data(),n,n,GDT_Float32,0,0)==CE_None);
        auto tilted=meta;
        tilted["bands"]=Json::array({{}, {}, {30,40,50,60}, {30,40,50,60}});
        tilted["noData"]="NaN";
        Source in{std::move(slope),tilted,{0,0,2.5,2.5}};
        auto edge=[&](Box b,unsigned level,int axis,int at) {
            std::set<Vertex> nodes;
            const auto block=window(in,b,rectangle(b),level,Json{{"areas",false},{"contours",true}});
            for(auto& s:block.shapes) for(auto& p:s.paths) for(auto v:p) if(v[axis]==at) nodes.insert(v);
            return nodes;
        };
        auto joined=[&](unsigned level,double size) {
            const int at=int(std::lround(size*1e7));
            const auto west=edge({0,0,size,size},level,0,at),south=edge({0,0,size,size},level,1,at);
            return !west.empty() && !south.empty() && west==edge({size,0,2*size,size},level,0,at) &&
                south==edge({0,size,size,2*size},level,1,at);
        };
        in.meta["resolutionMetres"]=463;
        check(joined(3,1.25));
        in.meta["detailDensity"]=1734;
        in.meta["bands"][3]={57,59,61,63};
        check(joined(4,.25));
        const auto approach=window(in,{0,0,.25,.25},rectangle({0,0,.25,.25}),4,Json{{"areas",true},{"contours",true}});
        check(!approach.shapes.empty());
        for(auto& s:approach.shapes) check(s.attributes.at("SCAMIN")=="200000");
        // Every sample of this tile is deeper than 30 m. The first interval
        // still starts at a listed level and the areas fill the whole tile.
        const Box deep{0,0,1.25,1.25};
        auto areas=[&](Json levels) {
            in.meta["bands"][2]=std::move(levels);
            return window(in,deep,rectangle(deep),3,Json{{"areas",true},{"contours",false}}).shapes;
        };
        double covered=0;
        std::set<std::pair<std::string,std::string>> intervals;
        for(auto& s:areas({10,20,40,50})) {
            intervals.emplace(s.attributes.at("DRVAL1"),s.attributes.at("DRVAL2"));
            for(auto& p:s.paths) for(size_t i=1;i<p.size();++i)
                covered+=(double(p[i-1][0])*p[i][1]-double(p[i][0])*p[i-1][1])/2e14;
        }
        check(intervals==std::set<std::pair<std::string,std::string>>{{"20","40"},{"40","50"},{"50","12000"}});
        check(std::abs(std::abs(covered)-1.25*1.25)<1e-4);
        // Shoaler water than the first level stays unknown.
        for(auto& s:areas({40,50})) check(s.attributes.at("DRVAL1")!="0");
        // Without any contour the broader chart remains the better context.
        check(areas({10,20}).empty());
    }

    // Project the same synthetic raster into Web Mercator. The small
    // northing distortion stays below half a sample across this fixture.
    OGRSpatialReference mercator;
    check(mercator.importFromEPSG(3857)==OGRERR_NONE);
    double metres=111319.49079327357;
    for(auto& value:gt) value*=metres;
    check(src.input->SetGeoTransform(gt)==CE_None && src.input->SetSpatialRef(&mercator)==CE_None);
    check(encode(draw(left,true,true))==encode(a));
    // Adjacent owners each produce their own portion of both isolines.
    auto split=[&](Box owner) {
        return window(src,left,rectangle(owner),3,Json{{"areas",true},{"contours",true}});
    };
    auto west=split({0,0,0.75,1.25}),east=split({0.75,0,1.25,1.25});
    std::set<Vertex> westEnds,eastEnds;
    for(auto* block:{&west,&east}) for(auto& shape:block->shapes)
        for(auto& path:shape.paths) for(auto v:path) {
            check(block==&west?v[0]<=7500000:v[0]>=7500000);
            if(!shape.polygon && v[0]==7500000)
                (block==&west?westEnds:eastEnds).insert(v);
        }
    check(westEnds.size()==2 && westEnds==eastEnds);

    // Pre-generated contours use the same clipping and OH7 writer as DEMs.
    auto driver=GetGDALDriverManager()->GetDriverByName("Memory");
    if(!driver) driver=GetGDALDriverManager()->GetDriverByName("MEM");
    Dataset vectors(driver->Create("",0,0,0,GDT_Unknown,nullptr));
    auto layer=vectors->CreateLayer("contours",&srs,wkbLineString,nullptr);
    OGRFieldDefn field("COTA",OFTString);
    check(layer && layer->CreateField(&field)==OGRERR_NONE);
    for(auto z:{"-40","-1,5","0"}) {
        OGRFeature f(layer->GetLayerDefn());
        f.SetField(0,z);
        OGRLineString line;
        line.addPoint(0.5,0.5);
        line.addPoint(2.0,0.5);
        check(f.SetGeometry(&line)==OGRERR_NONE && layer->CreateFeature(&f)==OGRERR_NONE);
    }
    meta["vector"]={{"field","COTA"}};
    Source linesIn{std::move(vectors),meta,{0,0,2.5,2.5}};
    auto westLines=isolines(linesIn,rectangle(left),3);
    auto eastLines=isolines(linesIn,rectangle(right),3);
    check(westLines.shapes.size()==1 && eastLines.shapes.size()==1 && westLines.points.empty());
    check(westLines.shapes.at(0).attributes.at("VALDCO")=="40" &&
          westLines.shapes[0].attributes.at("SCAMIN")=="700000");
    check(westLines.shapes[0].paths[0].back()==eastLines.shapes[0].paths[0].front());
    check(decode(encode(westLines))==westLines);

    // A better grid may cover a rebuilt source completely. The source then
    // leaves the catalog, but no cell it supplied may lose its depth. The new
    // owner also has a registered datum longer than 48 bytes.
    const fs::path root=fs::temp_directory_path()/"osea-superseded-depth",index=root/"catalog.json";
    fs::remove_all(root);
    fs::create_directories(root);
    const std::string pack=std::string(64,'d')+".pack",cell="b3_1150000000_-325000000.osea";
    const std::string neighbour="b3_1150000000_-312500000.osea";
    const Box bounds{115,-32.5,116.25,-31.25},beside{115,-31.25,116.25,-30};
    auto owner=[&](const std::string& key,const char* datum,const char* sha) {
        auto block=a;
        block.source.update({{"dataset",key},{"datum",datum},{"sha256",sha},{"region","australia"},
            {"navigationSuitable",false},{"processingSha256",std::string(64,'b')}});
        return Layers::mapped_type{{key,block}};
    };
    auto prior=owner("ga-perth-2026","MSL","a8d2b62d9d530042c00d7520e09e57defe6109d00300fa34cf6dbcc40843aeb9");
    prior.at("ga-perth-2026").source["rasterSha256"]="a4e448f5305a770fb5cddf2538810f85ad7e80f9a5a1a3698d1e4887c4bed79f";
    const auto better=owner("au-imas-fremantle-shallow","IMAS native composite vertical reference (unspecified)",
        "de288ab382e3668550cd3030a9a29878a3d8ed999f81a5a1a611d1961289263f");
    Json fresh={{"format",7},{"schema",7},{"releases",{{"charts","https://example.org/tiles-"},{"catalog","https://example.org/"}}},{"coveragePolicy",3},{"bands",osea::bandTable()},
        {"assets",{{pack,{{"bytes",128},{"band",3},{"sha256",std::string(64,'d')},{"url","https://example.org/tiles-"+osea::packSquare(bounds)+"/"+pack}}}}},
        {"tiles",Json::array({{{"id",cell},{"pack",pack},{"offset",0},{"length",64},{"features",{1}},
            {"sha256",std::string(64,'e')},{"bounds",bounds},{"display",bounds}},
            {{"id",neighbour},{"pack",pack},{"offset",64},{"length",64},{"features",{1}},
            {"sha256",std::string(64,'f')},{"bounds",beside},{"display",beside}}})}};
    fresh["generation"]=digest(fresh.dump()+"\n");
    save(index,fresh.dump()+"\n");
    attachTiles(index,[&](const std::string&) { return prior; });
    const Json rebuild={"ga-perth-2026"};
    std::string lost;
    try {
        attachTiles(index,[&](const std::string& id) { return id==cell?Layers::mapped_type{}:better; },nullptr,rebuild);
    } catch(const std::exception& e) { lost=e.what(); }
    check(lost.ends_with(cell) && osea::Catalog::open(index).tiles.at(0).depthSource=="ga-perth-2026");
    attachTiles(index,[&](const std::string&) { return better; },nullptr,rebuild);
    const auto updated=osea::Catalog::open(index);
    check(updated.tiles.at(0).depthSource=="au-imas-fremantle-shallow" &&
          updated.metadata.at("hydrography").size()==1);
    fs::remove_all(root);
}
