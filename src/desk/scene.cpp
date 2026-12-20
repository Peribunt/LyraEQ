// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include "room_geometry.h"

using C = Control;
using namespace view;
namespace {
Point operator+(Point a, Point b) { return {a.x+b.x,a.y+b.y}; }
Point operator-(Point a, Point b) { return {a.x-b.x,a.y-b.y}; }
Point operator*(Point p, float f) { return {p.x*f,p.y*f}; }
float det(Point a, Point b) { return a.x*b.y-a.y*b.x; }
float length(Point a) { return std::hypot(a.x,a.y); }
Point mix(Point a, Point b, float t) { return a+(b-a)*t; }

struct WaveStyle {
    Color color;
    float pressure, softness, scatter;
};

// A visual summary of the material response, not a spectrum measurement.
// Low-passed woofers use the lowest octave rather than the midrange curve.
WaveStyle reflectedWave(int material, bool bass)
{
    const auto& loss = acoustics::absorption[material];
    const float low = float(1-loss[0]);
    const float mid = float(1-(loss[1]+loss[2]+loss[3])/3);
    const float high = float(1-(loss[4]+loss[5]+loss[6])/3);
    const float power = bass ? low : .15f*low+.45f*mid+.4f*high;
    const float scatter = float(acoustics::scattering(material));
    const float softness = bass ? .85f : std::min(1.f,1-high+.6f*scatter);
    const Color color = scatter>=.35f ? 0x81e5cd : bass || high<.65f ? 0xffbe7a :
                        high>.92f ? 0x94dafe : 0xd1e5e9;
    return {color,std::sqrt(power*(1-scatter)),softness,scatter};
}
Point coordinates(Point x, Point y, Point p)
{
    const float divisor = det(x,y);
    return {det(p,y)/divisor,det(x,p)/divisor};
}
}

bool Quad::contains(Point p) const
{
    if (std::abs(det(b-a,d-a)) < 1) return false;
    const Point uv = coordinates(b-a,d-a,p-a);
    return uv.x>=0 && uv.x<=1 && uv.y>=0 && uv.y<=1;
}

Point RoomCamera::project(float x, float y, float z) const
{
    return origin + axis[0]*x + axis[1]*y + axis[2]*z;
}

Point RoomCamera::floorDelta(Point p) const { return coordinates(axis[0],axis[1],p); }

float RoomCamera::listenerDepth() const
{
    // A horizontal compass foreshortens with the floor. Keep its near and
    // far grips outside the head even when looking almost level at it.
    return std::max(.56f,std::sin(tilt));
}

Point BeamAxes::edge(float half, float sign) const
{
    return forward*(projection*std::cos(half))+side*(sign*std::sin(half));
}

float BeamAxes::width(Point offset) const
{
    // Nearest point on the handle's projected ellipse (f cos t, sin t).
    // Unlike inverting the projection, this also works looking down the beam.
    const float x = std::max(0.f,offset.x*forward.x+offset.y*forward.y);
    const float y = std::abs(offset.x*side.x+offset.y*side.y);
    float lo = 0, hi = RoomCamera::overhead;
    for (int i=0;i<12;++i) {
        const float t = (lo+hi)*.5f, s = std::sin(t), c = std::cos(t);
        if ((s-y)*c < (projection*c-x)*projection*s) lo = t;
        else hi = t;
    }
    return (lo+hi)*57.29577951f;
}

BeamAxes RoomCamera::beamAxes(float degrees, float pitch) const
{
    constexpr float radians = .01745329252f;
    const float a = degrees*radians, elevation = pitch*radians;
    const auto horizontal = axis[0]*std::sin(a)-axis[1]*std::cos(a);
    const auto projected = horizontal*std::cos(elevation)+axis[2]*std::sin(elevation);
    const float span = length(projected);
    const Point forward = span>.0001f*scale ? projected*(1/span) : horizontal*(1/length(horizontal));
    return {forward,{-forward.y,forward.x},std::min(1.f,span/scale)};
}

void RoomCamera::fit(const LyraRoom& room, Rect bounds)
{
    viewport = bounds;
    const float c = std::cos(yaw), s = std::sin(yaw), t = std::sin(tilt), v = topDown()?0:std::cos(tilt);
    const float w = room.width, d = room.depth, h = room.height;
    const float spanX = w*std::abs(c)+d*std::abs(s);
    const float spanY = t*(w*std::abs(s)+d*std::abs(c))+h*v;
    scale = zoom*std::min((bounds.right-bounds.left-159)/spanX,(bounds.bottom-bounds.top-68)/spanY);
    axis[0] = {scale*c,scale*s*t};
    axis[1] = {-scale*s,scale*c*t};
    axis[2] = {0,-scale*v};
    const Point center{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2-9};
    origin = center - (axis[0]*w+axis[1]*d+axis[2]*h)*.5f;
    side = s>=0 ? LYRA_LEFT : LYRA_RIGHT;
    end = c>=0 ? LYRA_FRONT : LYRA_BACK;
    for (int i=0; i<2; ++i) {
        faces[i] = {project(i*w,0,h),project(i*w,d,h),project(i*w,d,0),project(i*w,0,0)};
        faces[2+i] = {project(0,i*d,h),project(w,i*d,h),project(w,i*d,0),project(0,i*d,0)};
        faces[4+i] = {project(0,0,i*h),project(w,0,i*h),project(w,d,i*h),project(0,d,i*h)};
    }
}

int RoomCamera::pick(Point p) const
{
    if (p.x<viewport.left || p.y<viewport.top || p.x>viewport.right || p.y>viewport.bottom) return -1;
    if (topDown()) {
        // An overhead wall projects to a line; give each edge a hit strip.
        const auto& q = faces[LYRA_FLOOR];
        if (p.x>=q.a.x-7 && p.x<=q.c.x+7 && p.y>=q.a.y-7 && p.y<=q.c.y+7) {
            if (std::abs(p.x-q.a.x)<=7) return LYRA_LEFT;
            if (std::abs(p.x-q.c.x)<=7) return LYRA_RIGHT;
            if (std::abs(p.y-q.a.y)<=7) return LYRA_FRONT;
            if (std::abs(p.y-q.c.y)<=7) return LYRA_BACK;
        }
    }
    if (!topDown()) for (int i=0;i<3;++i) {
        const auto r = surfaceTarget(i);
        if (p.x>=r.left && p.x<r.right && p.y>=r.top && p.y<r.bottom) return hiddenFace(i);
    }
    for (int id : {int(LYRA_FLOOR),side,end}) if (faces[id].contains(p)) return id;
    return -1;
}

void Desk::wavefronts(int index, float phase, float intensity, const LyraRoom& space, int selected)
{
    const auto& s = room.speakers[index];
    const float w = room.width, d = room.depth, h = room.height;
    using namespace acoustics;
    const auto X = camera.axis[0], Y = camera.axis[1], Z = camera.axis[2];
    const Beam beam(room.aim,index);
    const bool bass = room.woofer(index);
    const WaveStyle direct{0xfffbef,1,bass?.8f:0.f,0};
    WaveStyle returns[LYRA_SURFACES];
    if (room.order) for (int i=0;i<LYRA_SURFACES;++i) {
        returns[i] = reflectedWave(space.material[i],bass);
        if (selected>=0) returns[i].pressure *= selected==i ? 1.45f : .68f;
    }
    constexpr float pi = 3.14159265f, turn = 2*pi;
    // Split each wave at exact crossings with the surface boundaries. Testing
    // one midpoint per interval keeps the stroke inside the projected face.
    auto ring = [&](Point center,Point u,Point v,float x,float y,float a,float b,float radius2,
                    float gain,float base,float du,float dv,const WaveStyle& style) {
        gain *= style.pressure;
        if (radius2<=0 || gain<.0004f) return;
        const float dx = x-std::clamp(x,0.f,a), dy = y-std::clamp(y,0.f,b);
        const float fx = std::max(x,a-x), fy = std::max(y,b-y);
        if (radius2<dx*dx+dy*dy || radius2>fx*fx+fy*fy) return;
        const float radius = std::sqrt(radius2);
        float cuts[25] = {0,turn};
        int count = 2;
        // Sample the radiation pattern around broad arcs, including an
        // unbroken circle before the wave encounters its first wall.
        if (beam.exponent && gain>.04f && (du || dv))
            for (int i=1;i<16;++i) cuts[count++] = turn*i/16;
        auto split = [&](float distance,float rotation) {
            if (std::abs(distance)>=radius) return;
            const float angle = std::acos(distance/radius);
            for (float t : {rotation-angle,rotation+angle}) cuts[count++] = t<0 ? t+turn : t;
        };
        split(-x,0); split(a-x,0); split(-y,pi/2); split(b-y,pi/2);
        std::sort(cuts,cuts+count);
        for (int k=1; k<count; ++k) {
            const float start = cuts[k-1], sweep = cuts[k]-start, mid = start+sweep*.5f;
            const float px = x+radius*std::cos(mid), py = y+radius*std::sin(mid);
            if (sweep<.0001f || px<0 || px>a || py<0 || py>b) continue;
            const float directional = float(beam.pressure(base+du*(px-x)+dv*(py-y)));
            // Compress the display range so off-axis returns remain visible
            // against textured surfaces, even in a multi-source layout.
            const float alpha = std::sqrt(std::clamp(gain*directional,0.f,1.f));
            if (alpha<.005f) continue;
            const int steps = std::max(2,int(std::ceil(sweep*std::sqrt(radius*camera.scale))));
            arc.clear();
            for (int j=0; j<=steps; ++j) {
                const float t = start+sweep*j/steps;
                arc.push_back(center+u*(radius*std::cos(t))+v*(radius*std::sin(t)));
            }
            canvas.wave(arc,style.color,alpha,style.softness);
            // Fixed angular samples keep the diffuse wake attached to the
            // expanding arc instead of flickering when a clipping edge moves.
            if (style.scatter && alpha>.055f) {
                constexpr float spacing = turn/72;
                for (int n=int(std::ceil(start/spacing)); n*spacing<start+sweep; ++n) {
                    const float t = n*spacing;
                    const float lag = (3+(n*17)%23)*style.scatter/camera.scale;
                    if (radius<=lag) continue;
                    const float dx = (radius-lag)*std::cos(t), dy = (radius-lag)*std::sin(t);
                    if (x+dx<0 || x+dx>a || y+dy<0 || y+dy>b) continue;
                    canvas.circle(center+u*dx+v*dy,1.1f+style.scatter,style.color,alpha*style.scatter);
                }
            }
        }
    };

    const float limit = float(soundSpeed(room))*room.max_time_ms/1000;
    const float diagonal = std::hypot(w,d,h);
    const float trim = intensity*std::pow(10.f,room.speakerGain(index)/20)*std::max(1.f,diagonal*.38f);
    const float ear = float(earHeight);
    auto draw = [&](float r,float level) {
        if (r<.001f || level<=0) return;
        const float rr = r*r;
        const float gain = trim*level*float(pathGain(0,r));
        const float bx = float(beam.x)/r, by = float(beam.y)/r, bz = float(beam.z)/r;
        const float dz = ear-s.z;
        if (r<std::abs(dz))
            ring(camera.project(s.x,s.y,s.z),X,Y,s.x,s.y,w,d,rr,gain*(1-r/std::abs(dz)),0,bx,by,direct);
        ring(camera.project(s.x,s.y,ear),X,Y,s.x,s.y,w,d,rr-dz*dz,gain,bz*dz,bx,by,direct);
        if (!room.order || r>limit) return;

        // Reflect the source and its beam in each plane. Draw one footprint
        // on the surface itself, where the incident and mirror arcs coincide.
        for (int face=0;face<LYRA_SURFACES;++face) {
            const int axis = face/2;
            const float span = axis==0 ? w : axis==1 ? d : h;
            const float plane = face%2 ? span : 0;
            const float gap = plane-(axis==0 ? s.x : axis==1 ? s.y : s.z);
            if (!gap || rr<=gap*gap) continue;
            const auto& style = returns[face];
            const float x = s.x+(axis==0 ? 2*gap : 0);
            const float y = s.y+(axis==1 ? 2*gap : 0);
            const float z = s.z+(axis==2 ? 2*gap : 0);
            ring(camera.project(x,y,ear),X,Y,x,y,w,d,rr-(ear-z)*(ear-z),gain*.5f,
                 (axis==2?-bz:bz)*(ear-z),axis==0?-bx:bx,axis==1?-by:by,style);
            const float contact = gain*(face==selected ? .48f : .21f);
            const float slice = rr-gap*gap;
            if (face==camera.side)
                ring(camera.project(plane,s.y,s.z),Y,Z,s.y,s.z,d,h,slice,contact,bx*gap,by,bz,style);
            else if (face==camera.end)
                ring(camera.project(s.x,plane,s.z),X,Z,s.x,s.z,w,h,slice,contact,by*gap,bx,bz,style);
            else if (face==LYRA_FLOOR || (face==LYRA_CEILING && selected==face))
                ring(camera.project(s.x,s.y,plane),X,Y,s.x,s.y,w,d,slice,contact,bz*gap,bx,by,style);
        }
    };
    if (approximate) {
        for (float age=phase*.68f;age<1;age+=.68f)
            draw(diagonal*age,1-age*age);
    } else for (const auto& pulse : waves) {
        draw(pulse.distance,std::sqrt(pulse.source(index,room.mains()))*pulse.fade);
    }
}

void Desk::coverage(int speaker)
{
    const bool active = inspector==speaker+2;
    const bool plan = camera.topDown();
    if (!active && plan) return;
    const auto& source = room.speakers[speaker];
    const Point p = camera.project(source.x,source.y,source.z);
    const float width = room.aim.width_deg[speaker];
    if (!width) {
        if (!active) return;
        polygon.clear();
        for (int i=0;i<64;++i) {
            const float t = i*RoomCamera::overhead/16;
            polygon.push_back(p+(camera.axis[0]*std::cos(t)+camera.axis[1]*std::sin(t))*.85f);
        }
        canvas.cone(polygon,p,camera.scale*.85f,.6f);
        return;
    }

    // Draw the forward cap of the spherical sector. Its outer arc follows
    // the sphere horizon where visible, and the projected rim elsewhere.
    const auto axes = camera.beamAxes(room.aim.degrees[speaker],room.aim.pitch_deg[speaker]);
    const float span = active ? camera.beamSpan() : 1.45f*camera.scale;
    const float half = width*.00872664626f, s = std::sin(half), c = std::cos(half);
    const float f = axes.projection, depth = std::sqrt(1-f*f);
    const float horizon = f>c ? std::acos(c/f) : 0;
    const float join = horizon ? std::atan2(std::sin(horizon),depth*std::cos(horizon)) : 0;
    polygon.clear();
    auto curve = [&](float start,float end,float center,float rx,float ry) {
        if (end<=start) return;
        const int steps = std::max(2,int(std::ceil((end-start)*std::sqrt(span))));
        for (int i=0;i<=steps;++i) {
            const float t = start+(end-start)*i/steps;
            polygon.push_back(p+axes.forward*(span*(center+rx*std::cos(t)))+axes.side*(span*ry*std::sin(t)));
        }
    };
    curve(-RoomCamera::overhead,-join,f*c,depth*s,s);
    curve(-horizon,horizon,0,1,1);
    curve(join,RoomCamera::overhead,f*c,depth*s,s);

    // Taper from the grips to the cabinet. Only reveal the rear half of
    // the rim as the axis disappears behind the cabinet in an end-on view.
    const float endOn = 1-std::min(1.f,f*span/22);
    if (!endOn) polygon.push_back(p);
    else for (int i=1;i<32;++i) {
        const float t = i*RoomCamera::overhead/16;
        const float across = std::cos(t);
        const float along = f*c*std::abs(across)*(1-endOn)+(f*c-depth*s*std::sin(t))*endOn;
        polygon.push_back(p+axes.forward*(span*along)+axes.side*(span*s*across));
    }
    canvas.cone(polygon,p,span*(horizon ? 1 : f*c+depth*s),active ? 1.f : .28f);
    if (!active) return;

    for (int sign : {-1,1}) {
        const Point offset = axes.edge(half,float(sign))*span;
        const Point edge = p+offset;
        float distance = length(offset);
        const Point ray = offset*(1/distance);
        const float clearance = std::max(25.f,22*camera.scale/(plan?85.f:68.f)+10);
        for (int i=1;i<=room.speakerCount+1;++i) {
            const auto pos = location(i);
            const Point delta = camera.project(pos.x,pos.y,i==1 ? 1.2f : room.speakers[i-2].z)-p;
            const float normal = det(delta,ray);
            if (std::abs(normal)>=clearance) continue;
            const float along = delta.x*ray.x+delta.y*ray.y;
            const float offset = std::sqrt(clearance*clearance-normal*normal);
            if (std::abs(along-distance)<offset) distance = along+offset;
        }
        const Point handle = p+ray*distance;
        if (length(handle-edge)>1) canvas.line(edge,handle,white,1,.5f);
        const int id = sign*(speaker+2);
        const bool hot = zone(around(handle,10),C::BeamEdge,id) || pressed==Hit{C::BeamEdge,id};
        canvas.circle(handle,hot?6.f:4.5f,background);
        canvas.ring(handle,hot?5.f:3.5f,white,1.6f);
    }
}

void Desk::drawModel(int i, int face)
{
    const auto pos = location(i);
    const float z = i==1 ? 1.2f : room.speakers[i-2].z;
    const float angle = (i==1 ? room.facing_deg : room.aim.degrees[i-2])*.01745329252f;
    const auto light = lamp();
    const float dx = light.x-pos.x, dy = light.y-pos.y;
    const float c = std::cos(angle), s = std::sin(angle);
    const D2D1_VECTOR_3F local{dx*c+dy*s,dx*s-dy*c,light.z-z};
    const int mirror = face<0 ? -1 : face/2;
    float yaw = camera.yaw, tilt = camera.tilt;
    Point p = camera.project(pos.x,pos.y,z);
    Point base = camera.project(pos.x,pos.y,0);
    if (mirror>=0) {
        const float size[] = {room.width,room.depth,room.height};
        const float coord[] = {pos.x,pos.y,z};
        const float plane = (face%2)*size[mirror];
        const auto n = camera.axis[mirror];
        p = p+n*(2*(plane-coord[mirror]));
        base = base+n*(2*(plane-(mirror==2?0:coord[mirror])));
        if (mirror==0) yaw = -yaw;
        if (mirror==1) yaw = 2*RoomCamera::overhead-yaw;
        if (mirror==2) tilt = -tilt;
    }
    const float scale = std::max(.65f,camera.scale/(camera.topDown()?85.f:68.f));
    if (i!=1 && std::abs(base.y-p.y)>18*scale) {
        canvas.fill(box(base.x-11*scale,base.y-4*scale,22*scale,6*scale),background,3*scale);
        canvas.fill(box(base.x-10*scale,base.y-4*scale,20*scale,4*scale),faint,2*scale);
        canvas.line(base,p,background,4*scale);
        canvas.line(base-Point{1,0}*scale,p-Point{1,0}*scale,soft,scale,.65f);
    }
    const float pitch = i==1 ? 0.f : room.aim.pitch_deg[i-2]*.01745329252f;
    canvas.roomModel(p,i-1,yaw+angle,tilt,scale,local,pitch,mirror,i==1?headset:Headphones::None);
}

void Desk::roomLighting(int face, int material)
{
    const auto& q = camera.faces[face];
    const int axis = face/2;
    const auto l = lamp();
    const float height[] = {room.width,room.depth,room.height};
    const float coordinates[] = {l.x,l.y,l.z};
    const float distance = (face%2)*height[axis]-coordinates[axis];
    const auto u = camera.axis[axis==0 ? 1 : 0], v = camera.axis[axis==2 ? 1 : 2];
    const auto center = camera.project(l.x,l.y,l.z)+camera.axis[axis]*distance;
    polygon = {q.a,q.b,q.c,q.d};
    const bool glass = material==LYRA_GLASS;
    if (!canvas.beginMirror(polygon,1)) return;
    if (glass) {
        // Reflect the camera and geometry across this pane. Masking keeps
        // reflected objects out of neighbouring panes and the open cutaway.
        const float cosine = std::abs(det(u,v))/(camera.scale*camera.scale);
        const float reflection = .32f+.46f*std::pow(1-cosine,5.f);
        if (canvas.beginMirror(polygon,reflection)) {
            // Mirror the camera basis once, then project adjacent planes in
            // world space. This also works for a wall seen exactly edge-on.
            Point basis[] = {camera.axis[0],camera.axis[1],camera.axis[2]};
            const auto origin = camera.origin+basis[axis]*(2*(face%2)*height[axis]);
            basis[axis] = basis[axis]*-1;
            for (int other : {int(LYRA_FLOOR),camera.side,camera.end}) {
                const int n = other/2;
                if (n==axis || room.material[other]==LYRA_GLASS) continue;
                const int across = n==0 ? 1 : 0, down = n==2 ? 1 : 2;
                const Point start = origin+basis[n]*((other%2)*height[n]);
                const Point a = n==2 ? start : start+basis[2]*height[2];
                const Point b = a+basis[across]*height[across];
                const Point d = n==2 ? a+basis[1]*height[1] : start;
                if (std::abs(det(b-a,d-a))>=1)
                    canvas.material(room.material[other],a,b,d,height[across],height[down],.6f);
            }
            for (int i=2;i<=room.speakerCount+1;++i) drawModel(i,face);
            drawModel(1,face);
            const auto bulb = center+camera.axis[axis]*distance;
            canvas.illuminate(bulb,{1,0},{0,1},camera.scale*.85f,1);
            canvas.circle(bulb,camera.scale*.078f,white);
            canvas.endMirror();
        }
    }
    const float radius = std::sqrt(distance*distance+.6f);
    canvas.illuminate(center,u,v,4*radius,(glass?.36f:1.3f)/(radius*radius+2));
    if (face==LYRA_FLOOR) {
        for (int i=1;i<=room.speakerCount+1;++i) {
            const auto pos = location(i);
            const float z = i==1?1.2f:room.speakers[i-2].z;
            if (z>=l.z) continue;
            const float k = l.z/(l.z-z);
            const auto shadow = camera.project(l.x+(pos.x-l.x)*k,l.y+(pos.y-l.y)*k,0);
            const auto base = camera.project(pos.x,pos.y,0);
            if (i!=1) canvas.line(base,shadow,0,.055f*camera.scale,.19f);
            const float r = camera.scale*.15f*k;
            canvas.fill(box(shadow.x-r,shadow.y-r*.45f,r*2,r*.9f),0,r*.4f,.16f);
        }
    }
    canvas.endMirror();
}

void Desk::roomScene(float right)
{
    const Rect bounds{14,114,right-10,height-197};
    canvas.beginScene(bounds.right,bounds.bottom);
    auto viewport = bounds;
    viewport.bottom -= 34;
    camera.fit(room,viewport);
    const auto previousClip = clipRegions(viewport);
    zone(viewport,C::Orbit);
    canvas.clip(viewport);
    const bool top = camera.topDown();
    const int focus = pressed.id==C::Material && changed ? camera.pick(mouse) :
                      hover.id==C::Face && pressed.id==C::None ? hover.index : -1;
    const int selected = focus>=0 ? focus : inspector==0 || inspector==Room::soundTab ? surface : -1;
    LyraRoom previewRoom;
    const LyraRoom* space = &room;
    if (focus>=0 && pressed.id==C::Material) {
        previewRoom = room;
        previewRoom.material[focus] = pressed.index;
        space = &previewRoom;
    }
    auto material = [&](int face) { return space->material[face]; };
    const auto& floor = camera.faces[LYRA_FLOOR];
    auto poly = [&](const Quad& q,Color color,float opacity) {
        polygon = {q.a,q.b,q.c,q.d};
        canvas.area(polygon,color,bounds.top,bounds.bottom,opacity,opacity);
    };
    auto outline = [&](const Quad& q,Color color,float weight,float opacity) {
        canvas.line(q.a,q.b,color,weight,opacity); canvas.line(q.b,q.c,color,weight,opacity);
        canvas.line(q.c,q.d,color,weight,opacity); canvas.line(q.d,q.a,color,weight,opacity);
    };
    const Point drop{0,top?3.f:9.f};
    for (int i=3;i>0;--i) {
        const Point delta = drop*float(i);
        poly({floor.a+delta,floor.b+delta,floor.c+delta,floor.d+delta},0,.17f);
    }
    if (!top) {
        for (int i : {camera.side^1,camera.end^1}) {
            const auto& q = camera.faces[i];
            poly({q.d,q.c,q.c+drop,q.d+drop},i<2?0x555653:0x41413e,1);
            canvas.line(q.d+drop,q.c+drop,soft,1,.35f);
        }
    }
    for (int i : {int(LYRA_FLOOR),camera.side,camera.end}) {
        const auto& q = camera.faces[i];
        if (std::abs(det(q.b-q.a,q.d-q.a)) < 1) continue;
        const int mat = material(i);
        const float across = i<2 ? room.depth : room.width;
        const float down = i==LYRA_FLOOR ? room.depth : room.height;
        canvas.material(mat,q.a,q.b,q.d,across,down,i<2?.74f:1.f);
        poly(q,0,.09f);
        if (!top) roomLighting(i,mat);
        if (i==LYRA_FLOOR) {
            const float step = std::max(room.width,room.depth)>10 ? 2.f : 1.f;
            for (float x=step; x<room.width; x+=step) canvas.line(q.at(x/room.width,0),q.at(x/room.width,1),white,1,.13f);
            for (float y=step; y<room.depth; y+=step) canvas.line(q.at(0,y/room.depth),q.at(1,y/room.depth),white,1,.13f);
        } else {
            const Point cap{0,-4};
            poly({q.a,q.b,q.b+cap,q.a+cap},soft,.7f);
            canvas.line(q.a,q.b,white,1.2f,.65f);
            canvas.line(q.d,q.c,0,5,.28f);
            canvas.line(q.d,q.c,soft,1,.34f);
        }
        outline(q,soft,1,.38f);
        if (selected==i) {
            poly(q,white,focus==i?.13f:.045f);
            outline(q,white,focus==i?2.f:1.25f,.85f);
        }
    }
    if (!top && selected>=0 && selected!=camera.side && selected!=camera.end && selected!=LYRA_FLOOR) {
        const auto& q = camera.faces[selected];
        if (std::abs(det(q.b-q.a,q.d-q.a))>=1) {
            canvas.material(material(selected),q.a,q.b,q.d,selected<2 ? room.depth : room.width,
                            selected==LYRA_CEILING ? room.depth : room.height,focus==selected?.55f:.24f);
            if (material(selected)==LYRA_GLASS) roomLighting(selected,LYRA_GLASS);
        }
        outline(q,soft,1,.75f);
    }
    const auto point = [&](float x,float y,float z) { return camera.project(x,y,z); };
    if (!top) {
        const auto l = lamp();
        const auto bulb = point(l.x,l.y,l.z);
        canvas.illuminate(bulb,{1,0},{0,1},camera.scale*.68f,.38f);
        canvas.line(bulb-Point{.08f,0}*camera.scale,bulb+Point{.08f,0}*camera.scale,white,.045f*camera.scale);
    }
    const Point ear = point(room.listener_x,room.listener_y,1.2f);
    const bool live = animating();
    const bool preview = live && approximate;
    const float pulse = preview ? std::fmod((GetTickCount64()%4800)/4800.f*(top?2:3),1.f) : 0;
    const float speed = float(acoustics::soundSpeed(room));
    // In Real mode an orbit may span several beats, including a quiet gap.
    // Keep one actual bounce per main visible without manufacturing pulses.
    const bool orbiting = changed && (pressed.id==C::Orbit || pressed.id==C::Face);
    const bool showBounce = live && !approximate && room.order && (orbiting || pressed.id==C::RoomPoint);
    const bool solo = inspector>=2 && inspector<room.speakerCount+2;
    for (int i=0;i<room.speakerCount;++i) {
        const float alpha = solo && inspector!=i+2 ? .33f : 1;
        if (!top) {
            // Isolate the selected source in larger layouts. The other tabs
            // show the whole array with a shared brightness budget.
            if (room.speakerCount>2 && solo && inspector!=i+2) continue;
            if (live && (approximate || !waves.empty())) {
                const float level = !solo && room.speakerCount>2 ? 2.f/room.speakerCount : alpha;
                wavefronts(i,pulse,level,*space,selected);
            }
            if (!showBounce || (solo ? inspector!=i+2 : i>=std::min(2,room.mains()))) continue;
        }
        const auto& s = room.speakers[i];
        const Point source = point(s.x,s.y,s.z);
        const float level = alpha*std::pow(10.f,room.speakerGain(i)/40);
        if (reflections && room.order) {
            LyraReflection paths[LYRA_SURFACES];
            if (lyra_room_reflections_3d(space,&room.aim,i,paths)!=LYRA_OK) continue;
            if (!top) {
                int best = 0;
                for (int face=1;face<LYRA_SURFACES;++face)
                    if (paths[face].weight>paths[best].weight) best = face;
                const auto& path = paths[best];
                if (path.weight>0) {
                    const auto hit = point(path.x,path.y,path.z);
                    const auto color = reflectedWave(material(best),room.woofer(i)).color;
                    const float opacity = std::min(.58f,level*std::sqrt(path.weight));
                    canvas.line(source,hit,white,1,opacity*.65f);
                    canvas.line(hit,ear,color,1.25f,opacity);
                    canvas.circle(hit,2.2f,color,opacity);
                }
                continue;
            }
            for (int face=0;face<LYRA_SURFACES;++face) {
                const auto& r = paths[face];
                if (!r.weight) continue;
                const bool highlight = face==selected;
                const auto hit = point(r.x,r.y,r.z);
                const auto style = reflectedWave(material(face),room.woofer(i));
                // Replace the path's 1 kHz loss with the same band mix as 3D.
                const float incident = r.weight/float(std::sqrt(acoustics::specularPower(material(face))));
                const float brightness = level*std::cbrt(incident)*(highlight?1.65f:.82f);
                const float intensity = std::min(1.f,brightness*style.pressure);
                const float weight = highlight?1.7f:1.f;
                canvas.line(source,hit,white,weight,std::min(.72f,brightness*.65f));
                canvas.line(hit,ear,style.color,weight+style.softness,intensity);
                const float span = length(ear-hit);
                if (style.scatter && span>1) {
                    const Point direction = (ear-hit)*std::min((highlight?48.f:26.f)/span,.55f);
                    const Point across{-direction.y,direction.x};
                    for (float spread : {-.9f,-.45f,.45f,.9f}) {
                        const Point end = hit+direction+across*(spread*style.scatter);
                        if (floor.contains(end)) canvas.line(hit,end,style.color,1.2f,
                            std::min(.85f,brightness*std::sqrt(style.scatter)));
                    }
                }
                canvas.circle(hit,highlight?3.5f:2.f,style.color,std::min(1.f,2*intensity));
                if (live && (highlight || inspector==i+2)) {
                    const float path = r.delay_ms*speed*.001f;
                    const float t = std::clamp(std::hypot(r.x-s.x,r.y-s.y,r.z-s.z)/path,.001f,.999f);
                    auto marker = [&](float f, float level) {
                        const auto p = f<t ? mix(source,hit,f/t) : mix(hit,ear,(f-t)/(1-t));
                        const Color color = f<t ? white : style.color;
                        const float opacity = level*std::min(1.f,brightness*(f<t ? 1 : style.pressure));
                        canvas.circle(p,5+level*4,color,.16f*opacity);
                        canvas.circle(p,2.3f,color,opacity);
                    };
                    if (preview) marker(std::fmod(pulse*2+face*.17f,1.f),1);
                    else for (const auto& wave : waves) {
                        const float strength = wave.source(i,room.mains());
                        if (strength && wave.distance<path)
                            marker(wave.distance/path,std::sqrt(strength)*wave.fade);
                    }
                }
            }
        }
        const float direct = std::min(1.f,level);
        canvas.line(source,ear,white,1.6f,.9f*direct);
        if (preview) {
            canvas.ring(source,18+pulse*30,white,1.2f,(1-pulse)*.36f*direct);
            canvas.circle(mix(source,ear,std::fmod(pulse*3,1.f)),2.3f,white,direct);
        } else if (live && !waves.empty()) {
            const float path = room.distance(i);
            for (const auto& wave : waves) {
                const float strength = wave.source(i,room.mains());
                if (!strength) continue;
                const float level = direct*std::sqrt(strength)*wave.fade;
                if (wave.distance<3) canvas.ring(source,18+wave.distance*10,white,1.2f,(1-wave.distance/3)*level);
                if (wave.distance<path) canvas.circle(mix(source,ear,wave.distance/path),3,white,level);
            }
        }
    }
    for (int i=0;i<room.mains();++i) coverage(i);
    const float scale = std::max(.65f,camera.scale/(top ? 85.f : 68.f));
    // Rotate in the head's horizontal plane before projecting the entire arc.
    // Normalizing the foreshortened centre ray exaggerates yaw near the horizon.
    const float heading = camera.yaw+room.facing_deg*.01745329252f;
    const float reach = std::max(44.f,54*scale), shortRadius = reach*camera.listenerDepth();
    const Point facing{std::sin(heading),-std::cos(heading)};
    const Point nose{facing.x*reach,facing.y*shortRadius};
    const Point tangent{-facing.y*reach,facing.x*shortRadius};
    polygon.clear();
    polygon.push_back(ear);
    for (int j=-10;j<=10;++j) {
        const float t = j*.043f;
        polygon.push_back(ear+nose*std::cos(t)+tangent*std::sin(t));
    }
    canvas.cone(polygon,ear,reach,inspector==1 ? 1.f : .72f);

    // Paint distant objects first, keeping the selected drag handle accessible.
    std::array<int,1+LYRA_MAX_SPEAKERS> order;
    const auto last = order.begin()+room.speakerCount+1;
    for (int i=0;i<=room.speakerCount;++i) order[i] = i+1;
    if (!top) {
        auto depth = [&](int i) {
            const auto pos = location(i);
            const float z = i==1 ? 1.2f : room.speakers[i-2].z;
            return (pos.x*std::sin(camera.yaw)+pos.y*std::cos(camera.yaw))*std::cos(camera.tilt)
                    +z*std::sin(camera.tilt);
        };
        std::sort(order.begin(),last,[&](int a,int b) { return depth(a)<depth(b); });
    }
    if (inspector>=1 && inspector<=room.speakerCount+1) {
        auto active = std::find(order.begin(),last,inspector);
        std::rotate(active,active+1,last);
    }
    for (auto it=order.begin();it!=last;++it) {
        const int i = *it;
        const auto pos = location(i);
        const auto p = point(pos.x,pos.y,i==1?1.2f:room.speakers[i-2].z);
        const float radius = std::max(14.f,(top && i!=1 ? 19.f : 22.f)*scale);
        const bool hot = zone(around(p,radius),C::RoomPoint,i);
        if (!top) {
            const auto base = point(pos.x,pos.y,0);
            auto foot = [&](float half,float y,float h,Color color,float opacity) {
                canvas.fill(box(base.x-half*scale,base.y+y*scale,2*half*scale,h*scale),color,h*scale*.5f,opacity);
            };
            foot(15,-5,10,0,.22f);
            foot(11,-3,6,0,.34f);
        }
        if (hot || inspector==i) {
            canvas.circle(p,radius+2,white,.12f);
            canvas.ring(p,radius,white,1,.75f);
        }
        const bool canTurn = i==1 ? !followingHead() : inspector==i && !room.woofer(i-2) && !room.autoFace;
        Point forward{}, tip{};
        if (canTurn) {
            if (i==1) {
                tip = p+nose;
                forward = nose*(1/length(nose));
            } else {
                forward = camera.beamAxes(room.aim.degrees[i-2],room.aim.pitch_deg[i-2]).forward;
                tip = p+forward*(radius+14);
            }
        }
        if (!top || i==1) drawModel(i);
        if (i!=1) {
            const auto label = room.label(i-2);
            if (top) {
                canvas.fill(around(p,13*scale),white,4*scale);
                canvas.text(label,around(p,13*scale),std::round((room.woofer(i-2)?10:14)*scale),background,700,1);
            } else {
                Point badge = p-Point{0,19*scale+9};
                if (canTurn && std::abs(tip.x-badge.x)<24 && std::abs(tip.y-badge.y)<19)
                    badge.x += forward.x>0 ? -26 : 26;
                canvas.fill(box(badge.x-14,badge.y-9,28,18),background,4);
                canvas.text(label,around(badge,18),12,white,700,1);
            }
        }
        if (canTurn) {
            const Point wing{-forward.y*4,forward.x*4};
            const bool turning = zone(around(tip,10),C::Aim,i) || pressed==Hit{C::Aim,i};
            if (turning) canvas.circle(tip,11,background,.72f);
            for (float sign : {-1.f,1.f}) {
                const Point tail = tip-forward*4+wing*sign;
                canvas.line(tail,tip,white,turning?3.f:1.8f);
            }
        }
    }
    // Dimension annotations double as drag handles along the projected axes.
    auto dimension = [&](int axis,Point a,Point b,Point offset,float size) {
        Point m = mix(a,b,.5f)+offset;
        if (m.x<bounds.left || m.x>bounds.right || m.y<bounds.top || m.y>bounds.bottom) return;
        m.x = std::clamp(m.x,bounds.left+34,bounds.right-34);
        m.y = std::clamp(m.y,bounds.top+14,bounds.bottom-14);
        if (!top && m.x+34>camera.surfaceTarget(0).left && m.y-14<camera.surfaceTarget(2).bottom)
            m.x = camera.surfaceTarget(0).left-36;
        m.y = std::min(m.y,viewport.bottom-16);
        const Rect r = box(m.x-34,m.y-14,68,28);
        const bool hot = zone(r,C::Dimension,axis) || pressed==Hit{C::Dimension,axis};
        const Color ink = hot?white:muted;
        canvas.line(a,a+offset,ink,1,.45f); canvas.line(b,b+offset,ink,1,.45f);
        canvas.line(a+offset,b+offset,ink,1,.6f);
        canvas.circle(a+offset,2.4f,ink); canvas.circle(b+offset,2.4f,ink);
        if (editing == Hit{C::Dimension,axis}) drawSize(r);
        else {
            canvas.fill(r,hot?raised:background,5);
            canvas.text(number(imperial?L"%.2f ft":L"%.2f m",display(C::Width,size)),r,13,hot?white:soft,550,1);
        }
    };
    const auto& nearX = camera.faces[camera.side^1];
    const auto& nearY = camera.faces[camera.end^1];
    const float sign = (camera.side==LYRA_LEFT)==(camera.end==LYRA_FRONT) ? 1.f : -1.f;
    dimension(0,nearY.d,nearY.c,{top?0:-sign*16,25},room.width);
    dimension(1,nearX.d,nearX.c,{sign*(top?43.f:16.f),top?0.f:25.f},room.depth);
    if (!top) {
        const Point base = camera.side==LYRA_LEFT ? nearY.d : nearY.c;
        dimension(2,base,base+camera.axis[2]*room.height,{-sign*43,0},room.height);

        // Hidden planes share the viewport with the objects behind them.
        // Only the samples intercept input, never the translucent preview.
        for (int row=0;row<3;++row) {
            const Rect r = camera.surfaceTarget(row);
            const int face = camera.hiddenFace(row);
            zone(r,C::Face,face);
            const bool active = selected==face;
            Point a{r.left+7,r.top+25}, u{28,-13}, v{20,7};
            if (row) {
                const float slope = row==1 ? -9.f : 9.f;
                a = {r.left+14,r.top+12-slope*.5f};
                u = {34,slope};
                v = {0,20};
            }
            const Quad sample{a,a+u,a+u+v,a+v};
            canvas.fill(r,active?raised:background,5,active?.96f:.82f);
            canvas.material(material(face),sample.a,sample.b,sample.d,1.4f,1,1);
            outline(sample,active?white:soft,1,.9f);
            canvas.text(surfaces[face],{r.left+62,r.top,r.right,r.bottom},14,active?white:soft,550);
        }
    }
    canvas.unclip();
    restoreRegions(previousClip);
    canvas.endScene();
    const float y = bounds.bottom-34;
    for (int i=0; i<2; ++i) {
        const auto r = box(24.f+45*i,y,44,30);
        const bool hot = zone(r,C::Projection,i);
        const bool current = top==(i==1);
        if (hot || current) canvas.fill(r,raised,5);
        canvas.text(i?L"Plan":L"3D",r,13,current||hot?white:muted,550,1);
    }
    if (reflections) {
        if (!approximate) {
            const auto hint = !audio.available ? L"Monitor an output" : !waves.sounding() ? L"Listening for audio" :
                !waves.bpm() ? L"Finding beat" : std::to_wstring(waves.bpm())+
                (waves.halfTime() ? L" BPM · half-time" : L" BPM");
            canvas.text(hint,box(126,y,right-554,30),12,muted);
        }
        canvas.line({right-301,y+7},{right-301,y+23},border);
        for (int i=0;i<2;++i) {
            const Rect r = box(right-(i?371.f:420.f),y,i?62.f:49.f,30);
            const bool hot = zone(r,C::WaveMode,i);
            const bool active = approximate==(i!=0);
            canvas.text(i?L"Approx.":L"Real",r,13,active||hot?white:muted,active?600:450,1);
            if (active) canvas.line({r.left+10,y+28},{r.right-10,y+28},soft,1.5f);
        }
    }
    const Rect mirror = box(right-293,y,140,30);
    const bool mirrorHot = zone(mirror,C::MirrorPlacement);
    if (mirrorHot || room.mirrorPlacement) canvas.fill(mirror,raised,5);
    canvas.ring({mirror.left+18,y+15},6,soft,1.3f);
    if (room.mirrorPlacement) canvas.circle({mirror.left+18,y+15},3.4f,white);
    canvas.text(L"Mirror placing",box(mirror.left+34,y,mirror.right-mirror.left-34,30),13,room.mirrorPlacement?white:muted,500);
    const auto toggle = box(right-147,y,127,30);
    const bool hot = zone(toggle,C::Reflections);
    if (hot) canvas.fill(toggle,raised,5);
    canvas.ring({right-129,y+15},6,soft,1.3f);
    if (reflections) canvas.circle({right-129,y+15},3.4f,white);
    canvas.text(L"Reflections",box(right-113,y,93,30),13,reflections?white:muted,500);
}
