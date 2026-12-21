#include "../generator/hydro_topology.hpp"
#include <set>

int main() {
    GDALAllRegister();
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
    auto a=draw(left,true,true);
    check(a.points.empty() && a.source.at("datum")=="test datum");
    check(decode(encode(a))==a && encode(a)==encode(draw(left,true,true)));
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
    for(auto& s:lines.shapes) {
        check(!s.polygon);
        for(auto& path:s.paths) for(auto v:path)
            check(v[0]<1400000 || v[0]>2800000);
    }

    // Pre-generated contours use the same clipping and OH6 writer as DEMs.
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
    auto west=isolines(linesIn,rectangle(left),3);
    auto east=isolines(linesIn,rectangle(right),3);
    check(west.shapes.size()==1 && east.shapes.size()==1 && west.points.empty());
    check(west.shapes.at(0).attributes.at("VALDCO")=="40");
    check(west.shapes[0].paths[0].back()==east.shapes[0].paths[0].front());
    check(decode(encode(west))==west);
}
