// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "hydro_attach.hpp"
#include <gdalwarper.h>

namespace {
using Dataset=std::unique_ptr<GDALDataset>;
using Geometry=std::unique_ptr<OGRGeometry>;
using Box=osea::Bounds;
constexpr float missing=-32000;
struct Source {
    Dataset input;
    Json meta;
    Box bounds;
};
OGRPolygon rectangle(Box b) {
    OGRLinearRing ring;
    for (auto i:{0,1,2,3,0})
        ring.addPoint(b[i==1||i==2?2:0],b[i>=2?3:1]);
    OGRPolygon polygon;
    check(polygon.addRing(&ring)==OGRERR_NONE);
    return polygon;
}
// Depths stay on their chart for its whole display range. Twice the compilation
// scale would end at 1:180,000 on Approach, which is shown from 1:200,000.
int displayLimit(unsigned band) {
    check(band>=1 && band<=4);
    return band==1 ? osea::bands[0].scale*2 : osea::bands[band-2].floor;
}
Path coordinates(const OGRLineString& line) {
    Path path;
    for (const auto& point:line) {
        Vertex v{int(std::lround(point.getX()*1e7)),int(std::lround(point.getY()*1e7))};
        if(path.empty() || v!=path.back()) path.push_back(v);
    }
    return path;
}
void append(Block& out,const OGRGeometry& g,const Json& attrs,bool areas) {
    if(g.IsEmpty()) return;
    if (auto collection=dynamic_cast<const OGRGeometryCollection*>(&g)) {
        for(auto item:*collection) append(out,*item,attrs,areas);
    } else if (areas) {
        auto polygon=dynamic_cast<const OGRPolygon*>(&g);
        if(!polygon || polygon->get_Area()<1e-13) return;
        Shape shape{attrs,{},true};
        for(auto ring:*polygon) {
            auto path=coordinates(*ring);
            OGRLinearRing snapped;
            for(auto v:path) snapped.addPoint(v[0],v[1]);
            if(path.size()<4 || snapped.get_Area()==0) {
                if(ring==polygon->getExteriorRing()) return;
                continue;
            }
            shape.paths.push_back(std::move(path));
        }
        out.shapes.push_back(std::move(shape));
    } else if (auto line=dynamic_cast<const OGRLineString*>(&g)) {
        auto path=coordinates(*line);
        if(path.size()>1) out.shapes.push_back({attrs,{std::move(path)},false});
    }
}
void extract(GDALRasterBand* band,const OGRGeometry& clip,const std::vector<int>& levels,
             bool areas,Block& block,int scale) {
    auto driver=GetGDALDriverManager()->GetDriverByName("Memory");
    if(!driver) driver=GetGDALDriverManager()->GetDriverByName("MEM");
    check(driver);
    Dataset vector(driver->Create("",0,0,0,GDT_Unknown,nullptr));
    auto layer=vector->CreateLayer("depth",nullptr,wkbUnknown,nullptr);
    for(auto name:{"low","high"}) {
        OGRFieldDefn field(name,OFTReal);
        check(layer && layer->CreateField(&field)==OGRERR_NONE);
    }
    CPLStringList options;
    std::string list;
    for(int level:levels) list+=(list.empty()?"":",")+std::to_string(level);
    if(areas) {
        list+=",12000";
        options.SetNameValue("POLYGONIZE","YES");
        options.SetNameValue("ELEV_FIELD_MIN","0");
        options.SetNameValue("ELEV_FIELD_MAX","1");
    } else options.SetNameValue("ELEV_FIELD","0");
    options.SetNameValue("FIXED_LEVELS",list.c_str());
    options.SetNameValue("NODATA","-32000");
    check(GDALContourGenerateEx(band,layer,options.List(),nullptr,nullptr)==CE_None);
    double range[2]{};
    if(areas) check(band->ComputeRasterMinMax(FALSE,range)==CE_None);
    const auto first=block.shapes.size();
    size_t inferred=0;
    for(auto&& feature:*layer) {
        int low=feature->GetFieldAsInteger(0),high=feature->GetFieldAsInteger(1);
        bool shallowest=false;
        if(areas && low<levels.front()) {
            // GDAL ignores levels shallower than every sample and starts the
            // first interval at zero. Use the level all samples lie beyond, or
            // this area would be missing up to the edge of the tile.
            const auto next=std::ranges::lower_bound(levels,high);
            if(next!=levels.begin() && range[0]>=*std::prev(next)) {
                low=*std::prev(next);
                shallowest=true;
            }
        }
        if(low<levels.front() || (areas && high<=low)) continue;
        auto g=feature->GetGeometryRef();
        check(g);
        Geometry valid;
        if(areas && !g->IsValid()) {
            valid.reset(g->MakeValid());
            g=valid.get();
            check(g);
        }
        Geometry cut(g->Intersection(&clip));
        check(bool(cut));
        Json attrs={{"SCAMIN",std::to_string(scale)}};
        if(areas) {
            attrs["layer"]="DEPARE";
            attrs["DRVAL1"]=std::to_string(low);
            attrs["DRVAL2"]=std::to_string(high);
        } else {
            attrs["layer"]="DEPCNT";
            attrs["VALDCO"]=std::to_string(low);
        }
        const auto before=block.shapes.size();
        append(block,*cut,attrs,areas);
        if(shallowest) inferred+=block.shapes.size()-before;
    }
    // A tile without a single contour still takes the broader chart's depths.
    if(block.shapes.size()-first==inferred)
        block.shapes.erase(block.shapes.begin()+std::ptrdiff_t(first),block.shapes.end());
}

// Vector inputs have already been transformed and indexed in WGS84.
Block isolines(const Source& src,const OGRGeometry& clip,unsigned band) {
    Block block;
    block.source=src.meta;
    auto layer=src.input->GetLayerByName("contours");
    check(layer);
    const auto field=src.meta.at("vector").at("field").get<std::string>();
    int column=layer->GetLayerDefn()->GetFieldIndex(field.c_str());
    check(column>=0);
    const auto levels=src.meta.at("bands").at(band-1).get<std::vector<int>>();
    layer->SetSpatialFilter(const_cast<OGRGeometry*>(&clip));
    CPLErrorReset();
    for(auto&& row:*layer) {
        if(!row->IsFieldSetAndNotNull(column)) continue;
        std::string value=row->GetFieldAsString(column);
        std::replace(value.begin(),value.end(),',','.');
        size_t end=0;
        double level=std::stod(value,&end)*src.meta.at("sign").get<double>();
        check(end==value.size() && std::isfinite(level));
        if(std::find(levels.begin(),levels.end(),level)==levels.end()) continue;
        auto g=row->GetGeometryRef();
        check(g && g->getDimension()==1);
        Geometry cut(g->Intersection(&clip));
        check(bool(cut));
        append(block,*cut,{{"layer","DEPCNT"},{"VALDCO",std::to_string(int(level))},
            {"SCAMIN",std::to_string(displayLimit(band))}},false);
    }
    check(CPLGetLastErrorType()<CE_Failure);
    return block;
}

// A common angular lattice and two pixels of halo keep sampling identical
// either side of chart boundaries, even when the source CRS is projected.
int samplingDensity(const Json& meta,unsigned band) {
    // Keep one deterministic angular lattice per source and physical band.
    // Native nominal resolution is not a statement of survey accuracy.
    // Fine local models no longer force their detail lattice on 15-degree
    // overview cells. Coarse sources are never upsampled for Harbor.
    check(band>=1 && band<=4);
    const auto resolution=meta.value("resolutionMetres",0.);
    const int native=resolution>0 ?
        int(std::clamp(111000./resolution,1.,10000.)) : 1200;
    const int requested=meta.value("sampleDensity",meta.value("detailDensity",native));
    check(requested>0 && requested<=10000);
    // Chart grids start at tile corners. Only multiples of four fit a whole
    // number of samples in 1.25 and 0.25 degree tiles, so neighbours align.
    const int detail=(requested+3)/4*4;
    if(band==4) return detail;
    return std::min(detail,std::array{32,96,240}.at(band-1));
}
Dataset sampleGrid(const Source& src, Box b, const OGRGeometry& clip,unsigned band) {
    const int density=samplingDensity(src.meta,band);
    check(density>0 && density<=10000);
    const double step=1./density;
    int x0=-2,y0=-2,x1=int(std::round((b[2]-b[0])*density))+2,
        y1=int(std::round((b[3]-b[1])*density))+2;
    // Local high-resolution surveys require a finer lattice, but allocate
    // only the source intersection and halo, not the whole physical tile.
    {
        OGREnvelope env;
        clip.getEnvelope(&env);
        x0=std::max(x0,int(std::floor((env.MinX-b[0])*density))-2);
        y0=std::max(y0,int(std::floor((b[3]-env.MaxY)*density))-2);
        x1=std::min(x1,int(std::ceil((env.MaxX-b[0])*density))+2);
        y1=std::min(y1,int(std::ceil((b[3]-env.MinY)*density))+2);
    }
    const int width=x1-x0,height=y1-y0;
    check(width>0 && height>0 && int64_t(width)*height<=10000000);
    auto driver=GetGDALDriverManager()->GetDriverByName("MEM");
    Dataset grid(driver->Create("",width,height,1,GDT_Float32,nullptr));
    double gt[]={b[0]+x0*step,step,0,b[3]-y0*step,0,-step};
    OGRSpatialReference wgs;
    check(wgs.importFromEPSG(4326)==OGRERR_NONE);
    wgs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    check(grid->SetGeoTransform(gt)==CE_None && grid->SetSpatialRef(&wgs)==CE_None);
    auto raster=grid->GetRasterBand(1);
    check(raster->SetNoDataValue(missing)==CE_None && raster->Fill(missing)==CE_None);
    check(GDALReprojectImage(src.input.get(),nullptr,grid.get(),nullptr,GRA_NearestNeighbour,
                            0,0,nullptr,nullptr,nullptr)==CE_None);
    std::vector<float> row(width);
    const float factor=src.meta.at("sign").get<float>()*src.meta.value("metresPerUnit",1.f);
    const auto& nodata=src.meta.at("noData");
    const float sentinel=nodata.is_number()?nodata.get<float>():NAN;
    bool valid=false;
    for(int i=0;i<height;i++) {
        check(raster->RasterIO(GF_Read,0,i,width,1,row.data(),width,1,GDT_Float32,0,0)==CE_None);
        for(auto& v:row) {
            if(v==missing || v==sentinel || !std::isfinite(v)) v=missing;
            else { v*=factor; valid=true; }
        }
        check(raster->RasterIO(GF_Write,0,i,width,1,row.data(),width,1,GDT_Float32,0,0)==CE_None);
    }
    if(!valid) return {};
    return grid;
}

// Only claim sampled pixels. In particular a projected grid's enclosing
// geographic rectangle may span other countries and entire unsurveyed bays.
Geometry validCoverage(GDALRasterBand* band,const OGRGeometry& clip) {
    auto driver=GetGDALDriverManager()->GetDriverByName("Memory");
    if(!driver) driver=GetGDALDriverManager()->GetDriverByName("MEM");
    check(driver);
    Dataset ds(driver->Create("",0,0,0,GDT_Unknown,nullptr));
    check(bool(ds));
    auto layer=ds->CreateLayer("coverage",nullptr,wkbPolygon,nullptr);
    // GDAL virtual mask bands can have no owning dataset and therefore
    // no transform. Materialize just the byte mask of this bounded window.
    auto mem=GetGDALDriverManager()->GetDriverByName("MEM");
    Dataset pixels(mem->Create("",band->GetXSize(),band->GetYSize(),1,GDT_Byte,nullptr));
    double gt[6];
    check(pixels && band->GetDataset()->GetGeoTransform(gt)==CE_None &&
          pixels->SetGeoTransform(gt)==CE_None);
    auto mask=pixels->GetRasterBand(1);
    check(GDALRasterBandCopyWholeRaster(band->GetMaskBand(),mask,nullptr,nullptr,nullptr)==CE_None);
    check(layer && mask && GDALPolygonize(mask,mask,layer,-1,nullptr,nullptr,nullptr)==CE_None);
    OGRMultiPolygon footprint;
    for(auto&& feature:*layer) {
        auto polygon=feature->GetGeometryRef();
        check(polygon && footprint.addGeometry(polygon)==OGRERR_NONE);
    }
    Geometry valid(footprint.MakeValid());
    check(bool(valid));
    Geometry owned(valid->Intersection(&clip));
    check(bool(owned));
    return owned;
}

Block window(const Source& src, Box b, const OGRGeometry& clip,unsigned band,const Json& config,
             Geometry* owned=nullptr) {
    Block block;
    block.source=src.meta;
    auto grid=sampleGrid(src,b,clip,band);
    if(!grid) return block;
    auto raster=grid->GetRasterBand(1);
    if(owned) *owned=validCoverage(raster,clip);
    auto levels=src.meta.at("bands").at(band-1).get<std::vector<int>>();
    for(bool areas:{true,false})
        if(config.at(areas?"areas":"contours")==true)
            extract(raster,clip,levels,areas,block,displayLimit(band));
    return block;
}
}
