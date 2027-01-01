// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "hydro_raster.hpp"

namespace {
// Validation on the floating-point GDAL output is insufficient. Two
// distinct vertices on a saddle can collapse to a single E7 coordinate.
OGRPolygon snappedPolygon(const Shape& shape) {
    OGRPolygon polygon;
    for(const auto& path:shape.paths) {
        OGRLinearRing ring;
        for(auto v:path) ring.addPoint(v[0]/1e7,v[1]/1e7);
        check(polygon.addRing(&ring)==OGRERR_NONE);
    }
    return polygon;
}

void validateTopology(Block& block) {
    Block result;
    for(auto& shape:block.shapes) {
        if(!shape.polygon) {
            result.shapes.push_back(std::move(shape));
            continue;
        }
        auto polygon=snappedPolygon(shape);
        bool valid;
        {
            CPLErrorHandlerPusher quiet(CPLQuietErrorHandler);
            valid=polygon.IsValid();
        }
        if(valid) {
            result.shapes.push_back(std::move(shape));
            continue;
        }
        Geometry repaired(polygon.MakeValid());
        check(bool(repaired));
        const auto start=result.shapes.size();
        append(result,*repaired,shape.attributes,true);
        // Discard collapsed linework, never promote it to a depth contour.
        for(auto i=start;i<result.shapes.size();++i)
            check(snappedPolygon(result.shapes[i]).IsValid());
    }
    block.shapes=std::move(result.shapes);
}
}
