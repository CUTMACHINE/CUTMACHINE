#include "VectorCanvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace {

constexpr double kPi = 3.14159265358979323846;
// A path's curves stray at most this far from their chords, in pixels; five
// halvings at most.
constexpr double kPathFlatness = 0.05;
constexpr int kPathDepth = 5;
// A glyph's, as Core Text draws it.
constexpr double kGlyphFlatness = 0.22;
// The circle Core Graphics approximates a quarter turn with.
constexpr double kKappa = 0.5522847498307936;

struct Point {
    double x = 0.0;
    double y = 0.0;
};

Point Apply(const MotionAffine& transform, Point point) {
    Point out;
    transform.Apply(point.x, point.y, out.x, out.y);
    return out;
}

struct Contour {
    std::vector<Point> points;
    bool closed = false;
};

// How far a curve strays from its chord at most: three quarters of its
// largest second difference for a cubic, a quarter of it for a quadratic.
double CubicStray(Point a, Point b, Point c, Point d) {
    return 0.75 *
           std::max(std::hypot(a.x - 2 * b.x + c.x, a.y - 2 * b.y + c.y),
                    std::hypot(b.x - 2 * c.x + d.x, b.y - 2 * c.y + d.y));
}

double QuadStray(Point a, Point b, Point c) {
    return 0.25 * std::hypot(a.x - 2 * b.x + c.x, a.y - 2 * b.y + c.y);
}

Point Mid(Point a, Point b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

void HalveCubic(std::vector<Point>& out, Point a, Point b, Point c, Point d,
                double flatness, int depth) {
    if (depth >= kPathDepth || CubicStray(a, b, c, d) <= flatness) {
        out.push_back(d);
        return;
    }
    const Point ab = Mid(a, b);
    const Point bc = Mid(b, c);
    const Point cd = Mid(c, d);
    const Point abc = Mid(ab, bc);
    const Point bcd = Mid(bc, cd);
    const Point middle = Mid(abc, bcd);
    HalveCubic(out, a, ab, abc, middle, flatness, depth + 1);
    HalveCubic(out, middle, bcd, cd, d, flatness, depth + 1);
}

void HalveQuad(std::vector<Point>& out, Point a, Point b, Point c,
               double flatness, int depth) {
    if (depth >= kPathDepth || QuadStray(a, b, c) <= flatness) {
        out.push_back(c);
        return;
    }
    const Point ab = Mid(a, b);
    const Point bc = Mid(b, c);
    const Point middle = Mid(ab, bc);
    HalveQuad(out, a, ab, middle, flatness, depth + 1);
    HalveQuad(out, middle, bc, c, flatness, depth + 1);
}

// Core Text's glyphs: the whole curve in 2^k equal parts, k the fewest
// halvings that bring its stray under the flatness.
int EqualParts(double stray, double flatness) {
    int parts = 1;
    while (stray > flatness && parts < 1024) {
        stray /= 4.0;
        parts *= 2;
    }
    return parts;
}

// The path through `transform`, its curves as lines.
std::vector<Contour> Flatten(const VectorPath& path,
                             const MotionAffine& transform, double flatness,
                             bool glyph) {
    std::vector<Contour> contours;
    size_t at = 0;
    Point start;
    Point last;
    const auto next = [&]() {
        const Point point{path.coords[at], path.coords[at + 1]};
        at += 2;
        return Apply(transform, point);
    };
    for (const VectorPath::Verb verb : path.verbs) {
        switch (verb) {
            case VectorPath::Verb::Move:
                start = last = next();
                contours.push_back({{start}, false});
                break;
            case VectorPath::Verb::Line:
                last = next();
                if (!contours.empty()) {
                    contours.back().points.push_back(last);
                }
                break;
            case VectorPath::Verb::Quad: {
                const Point control = next();
                const Point end = next();
                if (!contours.empty()) {
                    std::vector<Point>& out = contours.back().points;
                    if (glyph) {
                        const int parts =
                            EqualParts(QuadStray(last, control, end), flatness);
                        for (int part = 1; part <= parts; ++part) {
                            const double t = static_cast<double>(part) / parts;
                            const double u = 1.0 - t;
                            out.push_back(
                                {u * u * last.x + 2 * u * t * control.x +
                                     t * t * end.x,
                                 u * u * last.y + 2 * u * t * control.y +
                                     t * t * end.y});
                        }
                    } else {
                        HalveQuad(out, last, control, end, flatness, 0);
                    }
                }
                last = end;
                break;
            }
            case VectorPath::Verb::Cubic: {
                const Point first = next();
                const Point second = next();
                const Point end = next();
                if (!contours.empty()) {
                    std::vector<Point>& out = contours.back().points;
                    if (glyph) {
                        const int parts = EqualParts(
                            CubicStray(last, first, second, end), flatness);
                        for (int part = 1; part <= parts; ++part) {
                            const double t = static_cast<double>(part) / parts;
                            const double u = 1.0 - t;
                            const double a = u * u * u;
                            const double b = 3 * u * u * t;
                            const double c = 3 * u * t * t;
                            const double d = t * t * t;
                            out.push_back({a * last.x + b * first.x +
                                               c * second.x + d * end.x,
                                           a * last.y + b * first.y +
                                               c * second.y + d * end.y});
                        }
                    } else {
                        HalveCubic(out, last, first, second, end, flatness, 0);
                    }
                }
                last = end;
                break;
            }
            case VectorPath::Verb::Close:
                if (!contours.empty()) {
                    contours.back().closed = true;
                    // A path that goes on after a close starts again from
                    // where the closed one began.
                    contours.push_back({{start}, false});
                    last = start;
                }
                break;
        }
    }
    // Drop the empty starts a close leaves behind.
    contours.erase(std::remove_if(contours.begin(), contours.end(),
                                  [](const Contour& contour) {
                                      return contour.points.size() < 2 &&
                                             !contour.closed;
                                  }),
                   contours.end());
    return contours;
}

// A rectangle of pixels, [x0, x1) by [y0, y1).
struct Bounds {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;

    bool Empty() const { return x1 <= x0 || y1 <= y0; }
    int Width() const { return std::max(0, x1 - x0); }
    int Height() const { return std::max(0, y1 - y0); }
    Bounds Intersect(const Bounds& other) const {
        return {std::max(x0, other.x0), std::max(y0, other.y0),
                std::min(x1, other.x1), std::min(y1, other.y1)};
    }
    Bounds Union(const Bounds& other) const {
        if (Empty()) {
            return other;
        }
        if (other.Empty()) {
            return *this;
        }
        return {std::min(x0, other.x0), std::min(y0, other.y0),
                std::max(x1, other.x1), std::max(y1, other.y1)};
    }
};

// The pixels a set of polygons may touch.
Bounds PolygonBounds(const std::vector<std::vector<Point>>& polygons) {
    double left = std::numeric_limits<double>::infinity();
    double top = left;
    double right = -left;
    double bottom = -left;
    for (const auto& polygon : polygons) {
        for (const Point& point : polygon) {
            left = std::min(left, point.x);
            top = std::min(top, point.y);
            right = std::max(right, point.x);
            bottom = std::max(bottom, point.y);
        }
    }
    if (!(left <= right) || !(top <= bottom)) {
        return {};
    }
    const auto clampInt = [](double value) {
        return static_cast<int>(std::clamp(value, -1e9, 1e9));
    };
    return {clampInt(std::floor(left)), clampInt(std::floor(top)),
            clampInt(std::ceil(right)) + 1, clampInt(std::ceil(bottom)) + 1};
}

// Coverage as Core Graphics measures it: each pixel row cut into 32
// scanlines, on each the union of the spans the winding rule fills, covered
// exactly across. Two shapes that overlap within a pixel cover it once --
// a stroke's caps and joins, a dash meeting the next, a glyph's overlapping
// contours -- where adding their areas would cover it twice (to a level
// against Core Graphics on discs, overlaps and caps, measured).
class Coverage {
public:
    void Reset(const Bounds& region) {
        region_ = region;
        edges_.clear();
        cells_.assign(static_cast<size_t>(region.Width()) *
                          static_cast<size_t>(region.Height()),
                      0.0f);
    }

    const Bounds& Region() const { return region_; }

    void AddPolygon(const std::vector<Point>& polygon) {
        for (size_t index = 0; index < polygon.size(); ++index) {
            const Point& from = polygon[index];
            const Point& to = polygon[(index + 1) % polygon.size()];
            Edge edge{from.x - region_.x0,
                      from.y - region_.y0,
                      to.x - region_.x0,
                      to.y - region_.y0,
                      0.0,
                      1};
            if (edge.y0 == edge.y1 || !std::isfinite(edge.x0) ||
                !std::isfinite(edge.x1) || !std::isfinite(edge.y0) ||
                !std::isfinite(edge.y1)) {
                continue;
            }
            if (edge.y0 > edge.y1) {
                std::swap(edge.x0, edge.x1);
                std::swap(edge.y0, edge.y1);
                edge.direction = -1;
            }
            edge.slope = (edge.x1 - edge.x0) / (edge.y1 - edge.y0);
            edges_.push_back(edge);
        }
    }

    // The coverage of each pixel of the region.
    const std::vector<float>& Resolve(bool evenOdd) {
        std::sort(edges_.begin(), edges_.end(),
                  [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });
        const int width = region_.Width();
        const int height = region_.Height();
        std::vector<double> partial(static_cast<size_t>(width) + 1);
        std::vector<double> runs(static_cast<size_t>(width) + 1);
        std::vector<const Edge*> active;
        std::vector<std::pair<double, int>> crossings;
        size_t next = 0;
        constexpr double kShare = 1.0 / kScanlines;
        for (int row = 0; row < height; ++row) {
            // Edges that end above this row leave; those that start in it
            // come in.
            active.erase(std::remove_if(
                             active.begin(), active.end(),
                             [&](const Edge* edge) { return edge->y1 <= row; }),
                         active.end());
            while (next < edges_.size() && edges_[next].y0 < row + 1.0) {
                if (edges_[next].y1 > row) {
                    active.push_back(&edges_[next]);
                }
                ++next;
            }
            if (active.empty()) {
                continue;
            }
            std::fill(partial.begin(), partial.end(), 0.0);
            std::fill(runs.begin(), runs.end(), 0.0);
            bool touched = false;
            for (int scan = 0; scan < kScanlines; ++scan) {
                const double y = row + (scan + 0.5) * kShare;
                crossings.clear();
                for (const Edge* edge : active) {
                    if (edge->y0 <= y && y < edge->y1) {
                        crossings.emplace_back(
                            edge->x0 + (y - edge->y0) * edge->slope,
                            edge->direction);
                    }
                }
                if (crossings.size() < 2) {
                    continue;
                }
                std::sort(crossings.begin(), crossings.end());
                int winding = 0;
                for (size_t at = 0; at + 1 < crossings.size(); ++at) {
                    winding += crossings[at].second;
                    if (evenOdd ? (winding & 1) == 0 : winding == 0) {
                        continue;
                    }
                    const double left = std::max(0.0, crossings[at].first);
                    const double right = std::min(static_cast<double>(width),
                                                  crossings[at + 1].first);
                    if (!(right > left)) {
                        continue;
                    }
                    touched = true;
                    const auto first = static_cast<int>(left);
                    const auto last = static_cast<int>(right);
                    if (first == last) {
                        partial[first] += (right - left) * kShare;
                        continue;
                    }
                    partial[first] += (first + 1 - left) * kShare;
                    runs[first + 1] += kShare;
                    runs[last] -= kShare;
                    partial[last] += (right - last) * kShare;
                }
            }
            if (!touched) {
                continue;
            }
            float* cells = &cells_[static_cast<size_t>(row) * width];
            double run = 0.0;
            for (int column = 0; column < width; ++column) {
                run += runs[column];
                cells[column] = static_cast<float>(
                    std::clamp(run + partial[column], 0.0, 1.0));
            }
        }
        return cells_;
    }

private:
    static constexpr int kScanlines = 32;

    // From its top to its bottom, and which way it went.
    struct Edge {
        double x0;
        double y0;
        double x1;
        double y1;
        double slope;
        int direction;
    };

    Bounds region_;
    std::vector<Edge> edges_;
    std::vector<float> cells_;
};

double SignedArea(const std::vector<Point>& polygon) {
    double area = 0.0;
    for (size_t index = 0; index < polygon.size(); ++index) {
        const Point& a = polygon[index];
        const Point& b = polygon[(index + 1) % polygon.size()];
        area += a.x * b.y - b.x * a.y;
    }
    return area / 2.0;
}

// The convex hull of `points`, counter-clockwise in y-up terms (Andrew's
// monotone chain).
std::vector<Point> ConvexHull(std::vector<Point> points) {
    std::sort(points.begin(), points.end(), [](Point a, Point b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    const auto cross = [](Point o, Point a, Point b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::vector<Point> hull(points.size() * 2);
    size_t size = 0;
    for (const Point& point : points) {
        while (size >= 2 && cross(hull[size - 2], hull[size - 1], point) <= 0)
            --size;
        hull[size++] = point;
    }
    const size_t lower = size + 1;
    for (size_t index = points.size(); index-- > 1;) {
        const Point& point = points[index - 1];
        while (size >= lower &&
               cross(hull[size - 2], hull[size - 1], point) <= 0)
            --size;
        hull[size++] = point;
    }
    hull.resize(size > 0 ? size - 1 : 0);
    return hull;
}

// ---- Stroking, in user space.

// The points of an arc about `centre`, from angle `from` turning by `sweep`
// (radians), the first left out, the last included.
void AddArc(std::vector<Point>& out, Point centre, double radius, double from,
            double sweep, double flatness) {
    const double step =
        radius > flatness
            ? 2.0 * std::acos(std::clamp(1.0 - flatness / radius, -1.0, 1.0))
            : kPi / 2.0;
    const int parts = std::clamp(
        static_cast<int>(std::ceil(std::abs(sweep) / std::max(step, 1e-3))), 1,
        1024);
    for (int part = 1; part <= parts; ++part) {
        const double angle = from + sweep * part / parts;
        out.push_back({centre.x + radius * std::cos(angle),
                       centre.y + radius * std::sin(angle)});
    }
}

struct Stroker {
    const VectorStroke& style;
    double half = 0.5;
    double flatness = kPathFlatness;
    // Shapes: each a list of polygons, the first the outer one.
    std::vector<std::vector<std::vector<Point>>> shapes;

    static Point Normal(Point from, Point to, double half) {
        const double length = std::hypot(to.x - from.x, to.y - from.y);
        return {-(to.y - from.y) / length * half,
                (to.x - from.x) / length * half};
    }

    // The join at `point` between a segment whose normal is `before` and one
    // whose normal is `after`, on the side `side` (+1 or -1) of the line:
    // the outer side gets the join, the inner one goes through the point.
    void Join(std::vector<Point>& out, Point point, Point before, Point after,
              double side, bool outer) const {
        const Point from{point.x + side * before.x, point.y + side * before.y};
        const Point to{point.x + side * after.x, point.y + side * after.y};
        if (!outer) {
            out.push_back(from);
            out.push_back(point);
            out.push_back(to);
            return;
        }
        out.push_back(from);
        switch (style.join) {
            case VectorStroke::Join::Miter: {
                const double dot =
                    (before.x * after.x + before.y * after.y) / (half * half);
                const double cosHalf =
                    std::sqrt(std::max(0.0, (1.0 + dot) / 2));
                if (cosHalf > 1e-12 && 1.0 / cosHalf <= style.miter_limit) {
                    const double mx = before.x + after.x;
                    const double my = before.y + after.y;
                    const double length = std::hypot(mx, my);
                    if (length > 1e-12) {
                        const double reach = half / cosHalf;
                        out.push_back({point.x + side * mx / length * reach,
                                       point.y + side * my / length * reach});
                    }
                }
                break;
            }
            case VectorStroke::Join::Round: {
                const double start =
                    std::atan2(side * before.y, side * before.x);
                double sweep =
                    std::atan2(side * after.y, side * after.x) - start;
                while (sweep > kPi) {
                    sweep -= 2 * kPi;
                }
                while (sweep < -kPi) {
                    sweep += 2 * kPi;
                }
                AddArc(out, point, half, start, sweep, flatness);
                out.pop_back();
                break;
            }
            case VectorStroke::Join::Bevel:
                break;
        }
        out.push_back(to);
    }

    // The cap at `end` of a line arriving with normal `normal` and going on
    // with direction `forward`, from the side +1 to the side -1.
    void Cap(std::vector<Point>& out, Point end, Point normal,
             Point forward) const {
        const Point left{end.x + normal.x, end.y + normal.y};
        const Point right{end.x - normal.x, end.y - normal.y};
        switch (style.cap) {
            case VectorStroke::Cap::Butt:
                out.push_back(left);
                out.push_back(right);
                break;
            case VectorStroke::Cap::Square:
                out.push_back(left);
                out.push_back({left.x + forward.x, left.y + forward.y});
                out.push_back({right.x + forward.x, right.y + forward.y});
                out.push_back(right);
                break;
            case VectorStroke::Cap::Round: {
                out.push_back(left);
                const double start = std::atan2(normal.y, normal.x);
                // Through the forward direction: the turn whose sign
                // reaches it.
                const double cross =
                    normal.x * forward.y - normal.y * forward.x;
                AddArc(out, end, half, start, cross >= 0 ? kPi : -kPi,
                       flatness);
                break;
            }
        }
    }

    void Dot(Point point) {
        std::vector<Point> polygon;
        if (style.cap == VectorStroke::Cap::Round) {
            AddArc(polygon, point, half, 0.0, 2 * kPi, flatness);
        } else if (style.cap == VectorStroke::Cap::Square) {
            polygon = {{point.x - half, point.y - half},
                       {point.x + half, point.y - half},
                       {point.x + half, point.y + half},
                       {point.x - half, point.y + half}};
        }
        if (!polygon.empty()) {
            shapes.push_back({std::move(polygon)});
        }
    }

    void Stroke(Contour contour) {
        std::vector<Point>& points = contour.points;
        // Repeated points have no direction.
        points.erase(std::unique(points.begin(), points.end(),
                                 [](const Point& a, const Point& b) {
                                     return std::abs(a.x - b.x) < 1e-12 &&
                                            std::abs(a.y - b.y) < 1e-12;
                                 }),
                     points.end());
        if (contour.closed && points.size() > 1 &&
            std::abs(points.front().x - points.back().x) < 1e-12 &&
            std::abs(points.front().y - points.back().y) < 1e-12) {
            points.pop_back();
        }
        if (points.size() < 2) {
            if (!points.empty()) {
                Dot(points.front());
            }
            return;
        }
        const size_t count = points.size();
        const size_t segments = contour.closed ? count : count - 1;
        std::vector<Point> normals(segments);
        for (size_t index = 0; index < segments; ++index) {
            normals[index] =
                Normal(points[index], points[(index + 1) % count], half);
        }
        // The turn at each vertex: which side is outside.
        const auto turn = [&](size_t before, size_t after) {
            return normals[before].x * normals[after].y -
                   normals[before].y * normals[after].x;
        };
        std::vector<Point> left;
        std::vector<Point> right;
        if (contour.closed) {
            for (size_t index = 0; index < count; ++index) {
                const size_t before = (index + segments - 1) % segments;
                const double cross = turn(before, index);
                Join(left, points[index], normals[before], normals[index], 1.0,
                     cross < 0);
                Join(right, points[index], normals[before], normals[index],
                     -1.0, cross > 0);
            }
            std::reverse(right.begin(), right.end());
            const double leftArea = std::abs(SignedArea(left));
            const double rightArea = std::abs(SignedArea(right));
            if (leftArea >= rightArea) {
                shapes.push_back({std::move(left), std::move(right)});
            } else {
                shapes.push_back({std::move(right), std::move(left)});
            }
            return;
        }
        left.push_back(
            {points[0].x + normals[0].x, points[0].y + normals[0].y});
        right.push_back(
            {points[0].x - normals[0].x, points[0].y - normals[0].y});
        for (size_t index = 1; index + 1 < count; ++index) {
            const double cross = turn(index - 1, index);
            Join(left, points[index], normals[index - 1], normals[index], 1.0,
                 cross < 0);
            Join(right, points[index], normals[index - 1], normals[index], -1.0,
                 cross > 0);
        }
        const Point& lastNormal = normals[segments - 1];
        const Point& end = points[count - 1];
        left.push_back({end.x + lastNormal.x, end.y + lastNormal.y});
        right.push_back({end.x - lastNormal.x, end.y - lastNormal.y});
        // Left forward, the end cap, right backward, the start cap.
        std::vector<Point> outline = left;
        const auto forwardOf = [&](Point normal, double sign) {
            // The direction a normal is the left of, scaled to the half
            // width, `sign` turning it around.
            return Point{sign * normal.y, -sign * normal.x};
        };
        std::vector<Point> endCap;
        Cap(endCap, end, lastNormal, forwardOf(lastNormal, 1.0));
        outline.insert(outline.end(), endCap.begin() + 1, endCap.end() - 1);
        outline.insert(outline.end(), right.rbegin(), right.rend());
        std::vector<Point> startCap;
        const Point startNormal{-normals[0].x, -normals[0].y};
        Cap(startCap, points[0], startNormal, forwardOf(startNormal, 1.0));
        outline.insert(outline.end(), startCap.begin() + 1, startCap.end() - 1);
        shapes.push_back({std::move(outline)});
    }
};

// The dashes of a contour, each an open contour.
std::vector<Contour> Dash(const Contour& contour, std::vector<double> pattern,
                          double offset) {
    if (pattern.size() % 2 == 1) {
        const std::vector<double> again = pattern;
        pattern.insert(pattern.end(), again.begin(), again.end());
    }
    double total = 0.0;
    for (double& length : pattern) {
        length = std::max(0.0, length);
        total += length;
    }
    if (total <= 0.0) {
        return {contour};
    }
    std::vector<Point> points = contour.points;
    if (contour.closed && !points.empty()) {
        points.push_back(points.front());
    }
    size_t phase = 0;
    double left = 0.0;
    {
        double into = std::fmod(offset, total);
        if (into < 0.0) {
            into += total;
        }
        // Past every phase the offset reaches; a zero length where the
        // offset stops still starts a dash, a dot of its caps.
        for (size_t guard = 0;
             guard < 4 * pattern.size() &&
             (into > pattern[phase] ||
              (pattern[phase] > 0.0 && into == pattern[phase]));
             ++guard) {
            into -= pattern[phase];
            phase = (phase + 1) % pattern.size();
        }
        left = std::max(0.0, pattern[phase] - into);
    }
    std::vector<Contour> dashes;
    bool on = phase % 2 == 0;
    if (on && !points.empty()) {
        dashes.push_back({{points.front()}, false});
    }
    for (size_t index = 0; index + 1 < points.size(); ++index) {
        Point from = points[index];
        const Point to = points[index + 1];
        double length = std::hypot(to.x - from.x, to.y - from.y);
        while (length > 0.0) {
            if (left >= length) {
                left -= length;
                if (on) {
                    dashes.back().points.push_back(to);
                }
                break;
            }
            const double t = left / length;
            const Point cut{from.x + (to.x - from.x) * t,
                            from.y + (to.y - from.y) * t};
            if (on) {
                dashes.back().points.push_back(cut);
            }
            length -= left;
            from = cut;
            phase = (phase + 1) % pattern.size();
            on = !on;
            left = pattern[phase];
            if (on) {
                dashes.push_back({{cut}, false});
            }
        }
    }
    return dashes;
}

uint8_t Round8(double value) {
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 255.0)));
}

// White noise in [0, 1) of one pixel: the gradient's dither.
double Dither(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 0x8da6b343u ^
                 static_cast<uint32_t>(y) * 0xd8163841u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return static_cast<double>(h >> 8) / 16777216.0;
}

// What an unbounded dodge or burn stands at: far past either end, finite so
// that nothing multiplies it into a NaN.
constexpr double kUnbounded = 1e9;

double Separable(VectorBlend blend, double cb, double cs) {
    switch (blend) {
        case VectorBlend::Multiply:
            return cb * cs;
        case VectorBlend::Screen:
            return cb + cs - cb * cs;
        case VectorBlend::Overlay:
            return Separable(VectorBlend::HardLight, cs, cb);
        case VectorBlend::Darken:
            return std::min(cb, cs);
        case VectorBlend::Lighten:
            return std::max(cb, cs);
        // Core Graphics leaves dodge and burn unbounded until the colour is
        // mixed with what it covers: under a translucent source, a dodge
        // past white still lands on white (measured).
        case VectorBlend::ColorDodge:
            if (cb <= 0.0) {
                return 0.0;
            }
            return cs >= 1.0 ? kUnbounded : cb / (1.0 - cs);
        case VectorBlend::ColorBurn:
            if (cb >= 1.0) {
                return 1.0;
            }
            return cs <= 0.0 ? -kUnbounded : 1.0 - (1.0 - cb) / cs;
        case VectorBlend::HardLight:
            return cs <= 0.5 ? cb * 2 * cs
                             : Separable(VectorBlend::Screen, cb, 2 * cs - 1);
        // Core Graphics' soft light is not the W3C's: (1 - 2s) b^2 + 2 s b,
        // to a level on every channel measured.
        case VectorBlend::SoftLight:
            return (1 - 2 * cs) * cb * cb + 2 * cs * cb;
        case VectorBlend::Difference:
            return std::abs(cb - cs);
        case VectorBlend::Exclusion:
            return cb + cs - 2 * cb * cs;
        default:
            return cs;
    }
}

// `source` (premultiplied, [0, 1]) blended onto `dest` (8 bits), weighted
// by `coverage`: what is there where nothing covers, the blend where all
// does.
void Blend(uint8_t* dest, const double source[4], VectorBlend blend,
           double coverage) {
    if (coverage <= 0.0) {
        return;
    }
    if (blend == VectorBlend::Normal) {
        const double sa = source[3] * coverage;
        const double keep = 1.0 - sa;
        for (int channel = 0; channel < 4; ++channel) {
            dest[channel] = Round8(source[channel] * coverage * 255.0 +
                                   dest[channel] * keep);
        }
        if (dest[0] > dest[3] || dest[1] > dest[3] || dest[2] > dest[3]) {
            for (int channel = 0; channel < 3; ++channel) {
                dest[channel] = std::min(dest[channel], dest[3]);
            }
        }
        return;
    }
    double d[4];
    for (int channel = 0; channel < 4; ++channel) {
        d[channel] = dest[channel] / 255.0;
    }
    const double sa = source[3];
    const double da = d[3];
    double out[4];
    switch (blend) {
        case VectorBlend::PlusLighter:
            for (int channel = 0; channel < 4; ++channel) {
                out[channel] = std::min(1.0, source[channel] + d[channel]);
            }
            break;
        case VectorBlend::DestinationIn:
            for (int channel = 0; channel < 4; ++channel) {
                out[channel] = d[channel] * sa;
            }
            break;
        case VectorBlend::DestinationOut:
            for (int channel = 0; channel < 4; ++channel) {
                out[channel] = d[channel] * (1.0 - sa);
            }
            break;
        case VectorBlend::SourceAtop:
            for (int channel = 0; channel < 3; ++channel) {
                out[channel] = source[channel] * da + d[channel] * (1.0 - sa);
            }
            out[3] = da;
            break;
        default:
            out[3] = sa + da - sa * da;
            for (int channel = 0; channel < 3; ++channel) {
                const double cs = sa > 0.0 ? source[channel] / sa : 0.0;
                const double cb = da > 0.0 ? d[channel] / da : 0.0;
                out[channel] = source[channel] * (1.0 - da) +
                               d[channel] * (1.0 - sa) +
                               sa * da * Separable(blend, cb, cs);
            }
            break;
    }
    for (int channel = 0; channel < 4; ++channel) {
        const double mixed =
            d[channel] + (out[channel] - d[channel]) * coverage;
        dest[channel] = Round8(mixed * 255.0);
    }
    for (int channel = 0; channel < 3; ++channel) {
        dest[channel] = std::min(dest[channel], dest[3]);
    }
}

}  // namespace

// ---- VectorPath

void VectorPath::MoveTo(double x, double y) {
    verbs.push_back(Verb::Move);
    coords.insert(coords.end(), {x, y});
}

void VectorPath::LineTo(double x, double y) {
    verbs.push_back(Verb::Line);
    coords.insert(coords.end(), {x, y});
}

void VectorPath::QuadTo(double cx, double cy, double x, double y) {
    verbs.push_back(Verb::Quad);
    coords.insert(coords.end(), {cx, cy, x, y});
}

void VectorPath::CubicTo(double c1x, double c1y, double c2x, double c2y,
                         double x, double y) {
    verbs.push_back(Verb::Cubic);
    coords.insert(coords.end(), {c1x, c1y, c2x, c2y, x, y});
}

void VectorPath::Close() { verbs.push_back(Verb::Close); }

void VectorPath::AddRect(double x, double y, double width, double height) {
    MoveTo(x, y);
    LineTo(x + width, y);
    LineTo(x + width, y + height);
    LineTo(x, y + height);
    Close();
}

void VectorPath::AddRoundedRect(double x, double y, double width, double height,
                                double radius) {
    radius = std::min({radius, width / 2.0, height / 2.0});
    if (radius <= 0.0) {
        AddRect(x, y, width, height);
        return;
    }
    const double k = radius * kKappa;
    const double right = x + width;
    const double bottom = y + height;
    MoveTo(x + radius, y);
    LineTo(right - radius, y);
    CubicTo(right - radius + k, y, right, y + radius - k, right, y + radius);
    LineTo(right, bottom - radius);
    CubicTo(right, bottom - radius + k, right - radius + k, bottom,
            right - radius, bottom);
    LineTo(x + radius, bottom);
    CubicTo(x + radius - k, bottom, x, bottom - radius + k, x, bottom - radius);
    LineTo(x, y + radius);
    CubicTo(x, y + radius - k, x + radius - k, y, x + radius, y);
    Close();
}

void VectorPath::AddEllipse(double x, double y, double width, double height) {
    const double rx = width / 2.0;
    const double ry = height / 2.0;
    const double cx = x + rx;
    const double cy = y + ry;
    const double kx = rx * kKappa;
    const double ky = ry * kKappa;
    MoveTo(cx + rx, cy);
    CubicTo(cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    CubicTo(cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    CubicTo(cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    CubicTo(cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    Close();
}

// ---- VectorCanvas

struct VectorCanvas::Impl {
    // The clip: nothing outside `bounds`; inside, the mask's coverage (8
    // bits, rows of the bounds' width), or all of it without one.
    struct Clip {
        Bounds bounds;
        std::shared_ptr<const std::vector<uint8_t>> mask;

        double At(int x, int y) const {
            if (x < bounds.x0 || y < bounds.y0 || x >= bounds.x1 ||
                y >= bounds.y1) {
                return 0.0;
            }
            if (!mask) {
                return 1.0;
            }
            return (*mask)[static_cast<size_t>(y - bounds.y0) * bounds.Width() +
                           (x - bounds.x0)] /
                   255.0;
        }
    };

    struct State {
        MotionAffine transform;
        double alpha = 1.0;
        VectorBlend blend = VectorBlend::Normal;
        Clip clip;
    };

    // A transparency layer: its pixels over `bounds`, what was drawn in it,
    // and the state it began in, which lays it back.
    struct Layer {
        Bounds bounds;
        std::vector<uint8_t> pixels;
        Bounds drawn;
    };

    VectorCanvas& canvas;
    std::vector<State> states;
    std::vector<Layer> layers;
    Coverage coverage;

    explicit Impl(VectorCanvas& owner) : canvas(owner) {
        State initial;
        initial.clip.bounds = {0, 0, owner.width_, owner.height_};
        states.push_back(initial);
    }

    State& Now() { return states.back(); }

    Bounds TargetBounds() const {
        return layers.empty() ? Bounds{0, 0, canvas.width_, canvas.height_}
                              : layers.back().bounds;
    }

    uint8_t* PixelAt(int x, int y) {
        if (layers.empty()) {
            return &canvas
                        .pixels_[(static_cast<size_t>(y) * canvas.width_ + x) *
                                 4];
        }
        Layer& layer = layers.back();
        return &layer.pixels[(static_cast<size_t>(y - layer.bounds.y0) *
                                  layer.bounds.Width() +
                              (x - layer.bounds.x0)) *
                             4];
    }

    void MarkDrawn(const Bounds& area) {
        if (!layers.empty()) {
            layers.back().drawn = layers.back().drawn.Union(area);
        }
    }

    // The pixels a drawing may change: the clip within the target.
    Bounds Limit() { return Now().clip.bounds.Intersect(TargetBounds()); }

    // The coverage of polygons in pixels, within `limit`.
    const std::vector<float>* Rasterize(
        const std::vector<std::vector<Point>>& polygons, const Bounds& limit,
        bool evenOdd) {
        const Bounds area = PolygonBounds(polygons).Intersect(limit);
        if (area.Empty()) {
            return nullptr;
        }
        coverage.Reset(area);
        for (const auto& polygon : polygons) {
            if (polygon.size() > 2) {
                coverage.AddPolygon(polygon);
            }
        }
        return &coverage.Resolve(evenOdd);
    }

    // A colour laid over every pixel the polygons cover.
    void Paint(const std::vector<std::vector<Point>>& polygons,
               const MotionColor& color, bool evenOdd) {
        if (color.alpha <= 0.0 || Now().alpha <= 0.0) {
            return;
        }
        const std::vector<float>* cells = Rasterize(polygons, Limit(), evenOdd);
        if (cells == nullptr) {
            return;
        }
        const Bounds area = coverage.Region();
        const double alpha = std::clamp(color.alpha, 0.0, 1.0);
        const double source[4] = {std::clamp(color.red, 0.0, 1.0) * alpha,
                                  std::clamp(color.green, 0.0, 1.0) * alpha,
                                  std::clamp(color.blue, 0.0, 1.0) * alpha,
                                  alpha};
        const State& state = Now();
        for (int y = area.y0; y < area.y1; ++y) {
            for (int x = area.x0; x < area.x1; ++x) {
                const double covered =
                    (*cells)[static_cast<size_t>(y - area.y0) * area.Width() +
                             (x - area.x0)];
                if (covered <= 0.0) {
                    continue;
                }
                const double weight =
                    covered * state.clip.At(x, y) * state.alpha;
                Blend(PixelAt(x, y), source, VectorBlend::Normal, weight);
            }
        }
        MarkDrawn(area);
    }

    std::vector<std::vector<Point>> Polygons(const std::vector<Contour>& list) {
        std::vector<std::vector<Point>> polygons;
        polygons.reserve(list.size());
        for (const Contour& contour : list) {
            polygons.push_back(contour.points);
        }
        return polygons;
    }

    // The clip times `cells` over their region, nothing outside it.
    void Intersect(const std::vector<float>* cells, const Bounds& area) {
        State& state = Now();
        const Bounds bounds = area.Intersect(state.clip.bounds);
        auto mask = std::make_shared<std::vector<uint8_t>>(
            static_cast<size_t>(bounds.Width()) * bounds.Height(), 0);
        for (int y = bounds.y0; y < bounds.y1; ++y) {
            for (int x = bounds.x0; x < bounds.x1; ++x) {
                const double covered =
                    cells == nullptr
                        ? 1.0
                        : (*cells)[static_cast<size_t>(y - area.y0) *
                                       area.Width() +
                                   (x - area.x0)];
                (*mask)[static_cast<size_t>(y - bounds.y0) * bounds.Width() +
                        (x - bounds.x0)] =
                    Round8(covered * state.clip.At(x, y) * 255.0);
            }
        }
        state.clip.bounds = bounds;
        state.clip.mask = std::move(mask);
    }
};

VectorImage PremultipliedImage(int32_t width, int32_t height,
                               std::vector<uint8_t> straight, bool opaque) {
    VectorImage image;
    image.width = width;
    image.height = height;
    image.rgba = std::move(straight);
    if (!opaque) {
        for (size_t at = 0; at + 3 < image.rgba.size(); at += 4) {
            const int alpha = image.rgba[at + 3];
            for (size_t channel = 0; channel < 3; ++channel) {
                image.rgba[at + channel] = static_cast<uint8_t>(
                    (image.rgba[at + channel] * alpha + 127) / 255);
            }
        }
    }
    return image;
}

VectorCanvas::VectorCanvas(int32_t width, int32_t height)
    : width_(std::max<int32_t>(0, width)),
      height_(std::max<int32_t>(0, height)),
      pixels_(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4,
              0),
      impl_(std::make_unique<Impl>(*this)) {}

VectorCanvas::~VectorCanvas() = default;

void VectorCanvas::Save() { impl_->states.push_back(impl_->Now()); }

void VectorCanvas::Restore() {
    if (impl_->states.size() > 1) {
        impl_->states.pop_back();
    }
}

void VectorCanvas::Concat(const MotionAffine& transform) {
    impl_->Now().transform = impl_->Now().transform.After(transform);
}

void VectorCanvas::SetTransform(const MotionAffine& transform) {
    impl_->Now().transform = transform;
}

const MotionAffine& VectorCanvas::Transform() const {
    return impl_->states.back().transform;
}

void VectorCanvas::SetAlpha(double alpha) {
    impl_->Now().alpha = std::clamp(alpha, 0.0, 1.0);
}

void VectorCanvas::SetBlend(VectorBlend blend) { impl_->Now().blend = blend; }

void VectorCanvas::ClipPath(const VectorPath& path) {
    const std::vector<Contour> contours =
        Flatten(path, Transform(), kPathFlatness, false);
    const Bounds limit = impl_->Now().clip.bounds;
    const std::vector<float>* cells =
        impl_->Rasterize(impl_->Polygons(contours), limit, false);
    if (cells == nullptr) {
        impl_->Now().clip.bounds = {};
        impl_->Now().clip.mask.reset();
        return;
    }
    impl_->Intersect(cells, impl_->coverage.Region());
}

void VectorCanvas::ClipRect(double x, double y, double width, double height) {
    const MotionAffine& transform = Transform();
    // A rectangle on whole pixels is only bounds.
    if (transform.b == 0.0 && transform.c == 0.0) {
        double left = 0.0;
        double top = 0.0;
        double right = 0.0;
        double bottom = 0.0;
        transform.Apply(x, y, left, top);
        transform.Apply(x + width, y + height, right, bottom);
        if (left > right) {
            std::swap(left, right);
        }
        if (top > bottom) {
            std::swap(top, bottom);
        }
        if (left == std::floor(left) && top == std::floor(top) &&
            right == std::floor(right) && bottom == std::floor(bottom)) {
            Impl::Clip& clip = impl_->Now().clip;
            const Bounds rect{static_cast<int>(std::clamp(left, -1e9, 1e9)),
                              static_cast<int>(std::clamp(top, -1e9, 1e9)),
                              static_cast<int>(std::clamp(right, -1e9, 1e9)),
                              static_cast<int>(std::clamp(bottom, -1e9, 1e9))};
            if (!clip.mask) {
                clip.bounds = clip.bounds.Intersect(rect);
                return;
            }
            impl_->Intersect(nullptr, rect);
            return;
        }
    }
    VectorPath rect;
    rect.AddRect(x, y, width, height);
    ClipPath(rect);
}

namespace {

// The colour of a gradient at `t`, straight.
MotionColor GradientColor(const VectorGradient& gradient, double t) {
    const auto& stops = gradient.stops;
    if (stops.empty()) {
        return {0.0, 0.0, 0.0, 0.0};
    }
    t = std::clamp(t, 0.0, 1.0);
    if (t <= stops.front().first) {
        return stops.front().second;
    }
    for (size_t index = 0; index + 1 < stops.size(); ++index) {
        const double from = stops[index].first;
        const double to = stops[index + 1].first;
        if (t >= from && t <= to) {
            if (to <= from) {
                return stops[index + 1].second;
            }
            const double f = (t - from) / (to - from);
            const MotionColor& a = stops[index].second;
            const MotionColor& b = stops[index + 1].second;
            return {a.red + (b.red - a.red) * f,
                    a.green + (b.green - a.green) * f,
                    a.blue + (b.blue - a.blue) * f,
                    a.alpha + (b.alpha - a.alpha) * f};
        }
    }
    return stops.back().second;
}

// Where a user-space point falls along the gradient.
double GradientAt(const VectorGradient& gradient, double x, double y) {
    if (gradient.radial) {
        if (gradient.x1 <= 0.0 || gradient.y1 <= 0.0) {
            return 0.0;
        }
        const double dx = (x - gradient.x0) / gradient.x1;
        const double dy = (y - gradient.y0) / gradient.y1;
        return std::sqrt(dx * dx + dy * dy);
    }
    const double vx = gradient.x1 - gradient.x0;
    const double vy = gradient.y1 - gradient.y0;
    const double length = vx * vx + vy * vy;
    if (length <= 0.0) {
        return 0.0;
    }
    return ((x - gradient.x0) * vx + (y - gradient.y0) * vy) / length;
}

}  // namespace

void VectorCanvas::ClipGradientMask(const VectorGradient& gradient, double x,
                                    double y, double width, double height) {
    VectorPath box;
    box.AddRect(x, y, width, height);
    const std::vector<Contour> contours =
        Flatten(box, Transform(), kPathFlatness, false);
    const std::vector<float>* cells = impl_->Rasterize(
        impl_->Polygons(contours), impl_->Now().clip.bounds, false);
    if (cells == nullptr) {
        impl_->Now().clip.bounds = {};
        impl_->Now().clip.mask.reset();
        return;
    }
    const Bounds area = impl_->coverage.Region();
    const MotionAffine inverse = Transform().Inverse();
    std::vector<float> masked(*cells);
    for (int py = area.y0; py < area.y1; ++py) {
        for (int px = area.x0; px < area.x1; ++px) {
            float& cell =
                masked[static_cast<size_t>(py - area.y0) * area.Width() +
                       (px - area.x0)];
            if (cell <= 0.0f) {
                continue;
            }
            double ux = 0.0;
            double uy = 0.0;
            inverse.Apply(px + 0.5, py + 0.5, ux, uy);
            const MotionColor color =
                GradientColor(gradient, GradientAt(gradient, ux, uy));
            cell = static_cast<float>(cell * std::clamp(color.alpha, 0.0, 1.0));
        }
    }
    impl_->Intersect(&masked, area);
}

void VectorCanvas::FillPath(const VectorPath& path, const MotionColor& color,
                            bool even_odd) {
    const std::vector<Contour> contours =
        Flatten(path, Transform(), kPathFlatness, false);
    impl_->Paint(impl_->Polygons(contours), color, even_odd);
}

void VectorCanvas::FillGlyphs(const VectorPath& outlines,
                              const MotionColor& color,
                              const GlyphGrowth& growth) {
    const std::vector<Contour> contours =
        Flatten(outlines, Transform(), kGlyphFlatness, true);
    std::vector<std::vector<Point>> polygons = impl_->Polygons(contours);
    if (growth.left > 0.0 || growth.right > 0.0 || growth.up > 0.0 ||
        growth.down > 0.0) {
        // TEXTE-UI-2026-12 TU1 -- the outline swept by the rectangle: each
        // edge's sweep (the hull of the edge at the rectangle's corners)
        // and the inside, every shape turned the way the glyph's ink turns,
        // so that nonzero winding covers their union once and fills what a
        // hole loses.
        double area = 0.0;
        for (const auto& polygon : polygons) area += SignedArea(polygon);
        const double turn = area < 0.0 ? -1.0 : 1.0;
        const std::array<Point, 4> corners{{{-growth.left, -growth.up},
                                            {growth.right, -growth.up},
                                            {growth.right, growth.down},
                                            {-growth.left, growth.down}}};
        // The inside is carried by a point of the rectangle: its centre.
        const Point centre{(growth.right - growth.left) / 2.0,
                           (growth.down - growth.up) / 2.0};
        const size_t count = polygons.size();
        for (size_t index = 0; index < count; ++index) {
            const std::vector<Point> polygon = polygons[index];
            for (Point& point : polygons[index]) {
                point.x += centre.x;
                point.y += centre.y;
            }
            for (size_t at = 0; at < polygon.size(); ++at) {
                const Point a = polygon[at];
                const Point b = polygon[(at + 1) % polygon.size()];
                std::vector<Point> points;
                for (const Point& corner : corners) {
                    points.push_back({a.x + corner.x, a.y + corner.y});
                    points.push_back({b.x + corner.x, b.y + corner.y});
                }
                std::vector<Point> hull = ConvexHull(std::move(points));
                if (hull.size() < 3) {
                    continue;
                }
                if (SignedArea(hull) * turn < 0.0) {
                    std::reverse(hull.begin(), hull.end());
                }
                polygons.push_back(std::move(hull));
            }
        }
    }
    impl_->Paint(polygons, color, false);
}

void VectorCanvas::StrokePath(const VectorPath& path, const MotionColor& color,
                              const VectorStroke& stroke) {
    if (stroke.width <= 0.0 || path.Empty()) {
        return;
    }
    const MotionAffine& transform = Transform();
    const double scale = std::max(transform.LengthScale(), 1e-9);
    Stroker stroker{stroke};
    stroker.half = stroke.width / 2.0;
    stroker.flatness = kPathFlatness / scale;
    for (const Contour& contour :
         Flatten(path, MotionAffine{}, stroker.flatness, false)) {
        if (stroke.dash.empty()) {
            stroker.Stroke(contour);
            continue;
        }
        for (const Contour& dash :
             Dash(contour, stroke.dash, stroke.dash_offset)) {
            stroker.Stroke(dash);
        }
    }
    // Every shape turned the same way, so that two of them overlapping add
    // up instead of cancelling.
    std::vector<std::vector<Point>> polygons;
    for (auto& shape : stroker.shapes) {
        for (auto& polygon : shape) {
            for (Point& point : polygon) {
                point = Apply(transform, point);
            }
        }
        if (!shape.empty() && SignedArea(shape.front()) > 0.0) {
            for (auto& polygon : shape) {
                std::reverse(polygon.begin(), polygon.end());
            }
        }
        for (size_t index = 1; index < shape.size(); ++index) {
            // A hole turns the other way from its outline.
            if (SignedArea(shape[index]) < 0.0) {
                std::reverse(shape[index].begin(), shape[index].end());
            }
        }
        for (auto& polygon : shape) {
            polygons.push_back(std::move(polygon));
        }
    }
    impl_->Paint(polygons, color, false);
}

void VectorCanvas::FillGradient(const VectorGradient& gradient) {
    const Impl::State& state = impl_->Now();
    if (state.alpha <= 0.0 || gradient.stops.empty()) {
        return;
    }
    const Bounds area = impl_->Limit();
    const MotionAffine inverse = state.transform.Inverse();
    for (int y = area.y0; y < area.y1; ++y) {
        for (int x = area.x0; x < area.x1; ++x) {
            const double clip = state.clip.At(x, y);
            if (clip <= 0.0) {
                continue;
            }
            double ux = 0.0;
            double uy = 0.0;
            inverse.Apply(x + 0.5, y + 0.5, ux, uy);
            const MotionColor color =
                GradientColor(gradient, GradientAt(gradient, ux, uy));
            const double alpha = std::clamp(color.alpha, 0.0, 1.0);
            const double noise = Dither(x, y);
            const auto level = [&](double value) {
                return std::clamp(std::floor(value * 255.0 + noise), 0.0,
                                  255.0) /
                       255.0;
            };
            const double source[4] = {
                level(std::clamp(color.red, 0.0, 1.0) * alpha),
                level(std::clamp(color.green, 0.0, 1.0) * alpha),
                level(std::clamp(color.blue, 0.0, 1.0) * alpha), level(alpha)};
            Blend(impl_->PixelAt(x, y), source, VectorBlend::Normal,
                  clip * state.alpha);
        }
    }
    impl_->MarkDrawn(area);
}

namespace {

// TX7 (DEC75) -- a picture drawn smaller than it is. Reduced to about its
// size, then sampled between its pixels, it came out sharp where the
// samples fell on its pixels and soft half a pixel off: a map moving under
// a camera at 0.3 breathed from sharp to soft every eleven frames (Core
// Graphics breathes too, less under motion blur). Each canvas pixel is
// instead the picture under a Mitchell-Netravali filter (B = C = 1/3)
// stretched to the pixel's size on the picture, whose response hardly
// depends on where the pixel falls: on that map, within 1 % at every
// sixteenth of a pixel, where the sharpness used to vary four to one. To
// bound the samples it reads, the filter runs on the picture halved by
// 2 x 2 means (Halve) until a canvas pixel covers between sqrt(2) and 2 of
// its pixels: from a level where it covers one, the halving's blur and the
// dependence on the phase come back (0.12 of the sharpness on the map), and
// each level finer reads four times the samples.
constexpr double kMitchellRadius = 2.0;
constexpr double kLevelScale = 0.70710678118654752;

double Mitchell(double x) {
    constexpr double b = 1.0 / 3.0;
    constexpr double c = 1.0 / 3.0;
    x = std::fabs(x);
    if (x < 1.0) {
        return ((12 - 9 * b - 6 * c) * x * x * x +
                (-18 + 12 * b + 6 * c) * x * x + (6 - 2 * b)) /
               6;
    }
    if (x < 2.0) {
        return ((-b - 6 * c) * x * x * x + (6 * b + 30 * c) * x * x +
                (-12 * b - 48 * c) * x + (8 * b + 24 * c)) /
               6;
    }
    return 0.0;
}

// How many samples the filter reads along an axis where a canvas pixel
// covers 1 / `scale` of them.
int FilterTaps(double scale) {
    return static_cast<int>(std::ceil(2.0 * kMitchellRadius / scale)) + 1;
}

// The filter along one axis of a level `size` samples long, for a canvas
// pixel centred at `at` (in samples from the level's edge) and covering
// 1 / `scale` of them: `taps` indices, the edge samples repeated past the
// edges, and their weights, summing to one.
void FilterAt(double at, double scale, int size, int taps, int* index,
              float* weight) {
    const int first =
        static_cast<int>(std::floor(at - 0.5 - kMitchellRadius / scale)) + 1;
    double total = 0.0;
    double raw[64];
    const bool small = taps <= 64;
    for (int tap = 0; tap < taps; ++tap) {
        const double value = Mitchell((first + tap + 0.5 - at) * scale);
        if (small) {
            raw[tap] = value;
        }
        total += value;
        index[tap] = std::clamp(first + tap, 0, size - 1);
    }
    for (int tap = 0; tap < taps; ++tap) {
        const double value =
            small ? raw[tap] : Mitchell((first + tap + 0.5 - at) * scale);
        weight[tap] = static_cast<float>(total > 0.0 ? value / total : 0.0);
    }
}

// The picture halved, each pixel the rounded mean of the 2 x 2 it covers,
// an odd last row or column repeated. Only `need`, in the half's pixels, is
// computed; the rest stays transparent.
VectorImage Halve(const VectorImage& image, const Bounds& need) {
    VectorImage half;
    half.width = (image.width + 1) / 2;
    half.height = (image.height + 1) / 2;
    half.rgba.assign(static_cast<size_t>(half.width) * half.height * 4, 0);
    const Bounds region = need.Intersect({0, 0, half.width, half.height});
    for (int y = region.y0; y < region.y1; ++y) {
        const uint8_t* top =
            &image.rgba[static_cast<size_t>(2 * y) * image.width * 4];
        const uint8_t* bottom = &image.rgba[static_cast<size_t>(std::min(
                                                2 * y + 1, image.height - 1)) *
                                            image.width * 4];
        uint8_t* out =
            &half.rgba[(static_cast<size_t>(y) * half.width + region.x0) * 4];
        for (int x = region.x0; x < region.x1; ++x) {
            const size_t left = static_cast<size_t>(2 * x) * 4;
            const size_t right =
                static_cast<size_t>(std::min(2 * x + 1, image.width - 1)) * 4;
            for (int channel = 0; channel < 4; ++channel) {
                *out++ = static_cast<uint8_t>(
                    (top[left + channel] + top[right + channel] +
                     bottom[left + channel] + bottom[right + channel] + 2) /
                    4);
            }
        }
    }
    return half;
}

// TX7 -- the weight of the second of two neighbouring samples at `t`, from
// 0 to 1 between them. Core Graphics does not mix them linearly: measured on
// a picture drawn half as large again, its result is the two-tap filter of
// a Hamming-windowed sinc, w(x) = (0.63 + 0.37 cos(pi x)) sinc(x), within 3
// levels where the linear mix is 48 levels away -- sharper edges. A table
// of it, read with a linear step between entries.
// Built once, before any draw: a table read in a function's own static
// would be guarded at each of the two reads a pixel makes.
constexpr int kSecondSampleSteps = 1024;
const std::array<double, kSecondSampleSteps + 1> kSecondSampleWeights = [] {
    const auto window = [](double x) {
        if (x == 0.0) {
            return 1.0;
        }
        const double pi = 3.14159265358979323846;
        return (0.63 + 0.37 * std::cos(pi * x)) * std::sin(pi * x) / (pi * x);
    };
    std::array<double, kSecondSampleSteps + 1> values{};
    for (int step = 0; step <= kSecondSampleSteps; ++step) {
        const double at = static_cast<double>(step) / kSecondSampleSteps;
        const double first = window(at);
        const double second = window(1.0 - at);
        values[static_cast<size_t>(step)] = second / (first + second);
    }
    return values;
}();

// Each byte over 255, as the division gives it: read, not divided, four
// times a channel at each pixel a picture covers.
const std::array<double, 256> kByteUnits = [] {
    std::array<double, 256> values{};
    for (int byte = 0; byte < 256; ++byte) {
        values[static_cast<size_t>(byte)] = byte / 255.0;
    }
    return values;
}();

inline double SecondSampleWeight(double t) {
    const double position = std::clamp(t, 0.0, 1.0) * kSecondSampleSteps;
    const int below =
        std::min(static_cast<int>(position), kSecondSampleSteps - 1);
    const double fraction = position - below;
    return kSecondSampleWeights[static_cast<size_t>(below)] * (1.0 - fraction) +
           kSecondSampleWeights[static_cast<size_t>(below) + 1] * fraction;
}

}  // namespace

void VectorCanvas::DrawImage(const VectorImage& image,
                             const MotionAffine& image_to_user) {
    const Impl::State& state = impl_->Now();
    if (image.width <= 0 || image.height <= 0 || state.alpha <= 0.0 ||
        image.rgba.size() !=
            static_cast<size_t>(image.width) * image.height * 4) {
        return;
    }
    const MotionAffine toPixels = state.transform.After(image_to_user);
    const double w = image.width;
    const double h = image.height;
    const std::vector<std::vector<Point>> quad = {
        {Apply(toPixels, {0, 0}), Apply(toPixels, {w, 0}),
         Apply(toPixels, {w, h}), Apply(toPixels, {0, h})}};
    const std::vector<float>* cells =
        impl_->Rasterize(quad, impl_->Limit(), false);
    if (cells == nullptr) {
        return;
    }
    const Bounds area = impl_->coverage.Region();
    // TX7 (DEC75) -- reduced once it loses half a pixel along an axis, as
    // before; drawn at its size or larger, sampled between its pixels with
    // the weights of Core Graphics (SecondSampleWeight).
    const double alongX = std::hypot(toPixels.a, toPixels.b);
    const double alongY = std::hypot(toPixels.c, toPixels.d);
    const bool reduced = std::isfinite(alongX) && std::isfinite(alongY) &&
                         (w * alongX < w - 0.5 || h * alongY < h - 0.5);
    // The level of the picture the filter reads, how many of its pixels a
    // canvas pixel covers along each axis (at most one), and the samples
    // it reads there.
    std::vector<VectorImage> levels;
    const VectorImage* picture = &image;
    MotionAffine inverse = toPixels.Inverse();
    double scaleX = 1.0;
    double scaleY = 1.0;
    int tapsX = 0;
    int tapsY = 0;
    // Without a turn, the filter runs across then down, once a column and
    // once a row: `across` holds the picture filtered across at each canvas
    // column, for the rows `rowBegin` on.
    bool separable = false;
    std::vector<int> columnIndex;
    std::vector<float> columnWeight;
    std::vector<int> rowIndex;
    std::vector<float> rowWeight;
    std::vector<float> across;
    int rowBegin = 0;
    if (reduced) {
        int level = 0;
        scaleX = alongX;
        scaleY = alongY;
        while (std::max(scaleX, scaleY) * 2.0 <= kLevelScale &&
               (image.width >> level) > 1 && (image.height >> level) > 1) {
            ++level;
            scaleX *= 2.0;
            scaleY *= 2.0;
        }
        // At most one level pixel a canvas pixel; and a picture squeezed
        // to a sliver along one axis reads no more than its whole width
        // there, the filter's reach past it being its edge repeated.
        const int levelWidth = ((image.width - 1) >> level) + 1;
        const int levelHeight = ((image.height - 1) >> level) + 1;
        scaleX = std::clamp(scaleX, 2.0 * kMitchellRadius / levelWidth, 1.0);
        scaleY = std::clamp(scaleY, 2.0 * kMitchellRadius / levelHeight, 1.0);
        tapsX = FilterTaps(scaleX);
        tapsY = FilterTaps(scaleY);
        MotionAffine toLevel;
        toLevel.a = toLevel.d = static_cast<double>(1 << level);
        inverse = toPixels.After(toLevel).Inverse();
        // The level pixels the canvas pixels read, and those of the levels
        // below that make them.
        if (level > 0) {
            const double x0 = area.x0;
            const double y0 = area.y0;
            const double x1 = area.x1;
            const double y1 = area.y1;
            const Bounds reach = PolygonBounds(
                {{Apply(inverse, {x0, y0}), Apply(inverse, {x1, y0}),
                  Apply(inverse, {x1, y1}), Apply(inverse, {x0, y1})}});
            const int marginX = tapsX / 2 + 2;
            const int marginY = tapsY / 2 + 2;
            std::vector<Bounds> need(static_cast<size_t>(level) + 1);
            need[static_cast<size_t>(level)] = {
                reach.x0 - marginX, reach.y0 - marginY, reach.x1 + marginX,
                reach.y1 + marginY};
            for (int at = level; at > 1; --at) {
                const Bounds& above = need[static_cast<size_t>(at)];
                need[static_cast<size_t>(at) - 1] = {
                    above.x0 * 2, above.y0 * 2, above.x1 * 2, above.y1 * 2};
            }
            levels.reserve(static_cast<size_t>(level));
            for (int at = 1; at <= level; ++at) {
                levels.push_back(Halve(at == 1 ? image : levels.back(),
                                       need[static_cast<size_t>(at)]));
            }
            picture = &levels.back();
        }
        separable = toPixels.b == 0.0 && toPixels.c == 0.0 &&
                    toPixels.a != 0.0 && toPixels.d != 0.0;
        if (separable) {
            const int columns = area.Width();
            const int rows = area.Height();
            columnIndex.resize(static_cast<size_t>(columns) * tapsX);
            columnWeight.resize(columnIndex.size());
            for (int x = 0; x < columns; ++x) {
                double u = 0.0;
                double ignored = 0.0;
                inverse.Apply(area.x0 + x + 0.5, area.y0 + 0.5, u, ignored);
                FilterAt(u, scaleX, picture->width, tapsX,
                         &columnIndex[static_cast<size_t>(x) * tapsX],
                         &columnWeight[static_cast<size_t>(x) * tapsX]);
            }
            rowIndex.resize(static_cast<size_t>(rows) * tapsY);
            rowWeight.resize(rowIndex.size());
            int rowEnd = 0;
            rowBegin = picture->height;
            for (int y = 0; y < rows; ++y) {
                double ignored = 0.0;
                double v = 0.0;
                inverse.Apply(area.x0 + 0.5, area.y0 + y + 0.5, ignored, v);
                int* index = &rowIndex[static_cast<size_t>(y) * tapsY];
                FilterAt(v, scaleY, picture->height, tapsY, index,
                         &rowWeight[static_cast<size_t>(y) * tapsY]);
                rowBegin = std::min(rowBegin, index[0]);
                rowEnd = std::max(rowEnd, index[tapsY - 1] + 1);
            }
            rowEnd = std::max(rowEnd, rowBegin);
            across.assign(static_cast<size_t>(rowEnd - rowBegin) * columns * 4,
                          0.0f);
            for (int row = rowBegin; row < rowEnd; ++row) {
                const uint8_t* line =
                    &picture
                         ->rgba[static_cast<size_t>(row) * picture->width * 4];
                float* target =
                    &across[static_cast<size_t>(row - rowBegin) * columns * 4];
                for (int x = 0; x < columns; ++x) {
                    const int* index =
                        &columnIndex[static_cast<size_t>(x) * tapsX];
                    const float* weight =
                        &columnWeight[static_cast<size_t>(x) * tapsX];
                    float sum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    for (int tap = 0; tap < tapsX; ++tap) {
                        const uint8_t* pixel =
                            line + static_cast<size_t>(index[tap]) * 4;
                        for (int channel = 0; channel < 4; ++channel) {
                            sum[channel] += weight[tap] * pixel[channel];
                        }
                    }
                    for (int channel = 0; channel < 4; ++channel) {
                        target[x * 4 + channel] = sum[channel];
                    }
                }
            }
        }
    }
    std::vector<int> pixelIndexX(static_cast<size_t>(tapsX));
    std::vector<float> pixelWeightX(static_cast<size_t>(tapsX));
    std::vector<int> pixelIndexY(static_cast<size_t>(tapsY));
    std::vector<float> pixelWeightY(static_cast<size_t>(tapsY));
    // A filtered sample, 0 to 255 a channel, to the canvas's [0, 1]: the
    // filter's negative lobes may leave a colour past its alpha, or a
    // channel past either end.
    const auto settle = [&](const float sum[4], double source[4]) {
        const double alpha = std::clamp(sum[3] / 255.0, 0.0, 1.0);
        for (int channel = 0; channel < 3; ++channel) {
            source[channel] =
                std::clamp(sum[channel] / 255.0, 0.0, alpha) * state.alpha;
        }
        source[3] = alpha * state.alpha;
    };
    const auto pixel = [&](int x, int y) {
        x = std::clamp(x, 0, image.width - 1);
        y = std::clamp(y, 0, image.height - 1);
        return &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
    };
    const int columns = area.Width();
    for (int y = area.y0; y < area.y1; ++y) {
        for (int x = area.x0; x < area.x1; ++x) {
            const double covered =
                (*cells)[static_cast<size_t>(y - area.y0) * area.Width() +
                         (x - area.x0)];
            if (covered <= 0.0) {
                continue;
            }
            const double weight = covered * state.clip.At(x, y);
            if (weight <= 0.0) {
                continue;
            }
            double source[4];
            if (separable) {
                const int row = y - area.y0;
                const int* index = &rowIndex[static_cast<size_t>(row) * tapsY];
                const float* rowWeights =
                    &rowWeight[static_cast<size_t>(row) * tapsY];
                float sum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                for (int tap = 0; tap < tapsY; ++tap) {
                    const float* sample =
                        &across[(static_cast<size_t>(index[tap] - rowBegin) *
                                     columns +
                                 (x - area.x0)) *
                                4];
                    for (int channel = 0; channel < 4; ++channel) {
                        sum[channel] += rowWeights[tap] * sample[channel];
                    }
                }
                settle(sum, source);
            } else if (reduced) {
                double u = 0.0;
                double v = 0.0;
                inverse.Apply(x + 0.5, y + 0.5, u, v);
                // Turned: the filter along each of the picture's axes, at
                // each canvas pixel.
                FilterAt(u, scaleX, picture->width, tapsX, pixelIndexX.data(),
                         pixelWeightX.data());
                FilterAt(v, scaleY, picture->height, tapsY, pixelIndexY.data(),
                         pixelWeightY.data());
                float sum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                for (int down = 0; down < tapsY; ++down) {
                    const uint8_t* line =
                        &picture->rgba[static_cast<size_t>(pixelIndexY[down]) *
                                       picture->width * 4];
                    float row[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    for (int tap = 0; tap < tapsX; ++tap) {
                        const uint8_t* sample =
                            line + static_cast<size_t>(pixelIndexX[tap]) * 4;
                        for (int channel = 0; channel < 4; ++channel) {
                            row[channel] += pixelWeightX[tap] * sample[channel];
                        }
                    }
                    for (int channel = 0; channel < 4; ++channel) {
                        sum[channel] += pixelWeightY[down] * row[channel];
                    }
                }
                settle(sum, source);
            } else {
                double u = 0.0;
                double v = 0.0;
                inverse.Apply(x + 0.5, y + 0.5, u, v);
                u -= 0.5;
                v -= 0.5;
                const double fu = std::floor(u);
                const double fv = std::floor(v);
                const double tu = SecondSampleWeight(u - fu);
                const double tv = SecondSampleWeight(v - fv);
                const int iu = static_cast<int>(std::clamp(fu, -2.0, w + 1));
                const int iv = static_cast<int>(std::clamp(fv, -2.0, h + 1));
                const uint8_t* p00 = pixel(iu, iv);
                const uint8_t* p10 = pixel(iu + 1, iv);
                const uint8_t* p01 = pixel(iu, iv + 1);
                const uint8_t* p11 = pixel(iu + 1, iv + 1);
                for (int channel = 0; channel < 4; ++channel) {
                    source[channel] =
                        (kByteUnits[p00[channel]] * (1 - tu) * (1 - tv) +
                         kByteUnits[p10[channel]] * tu * (1 - tv) +
                         kByteUnits[p01[channel]] * (1 - tu) * tv +
                         kByteUnits[p11[channel]] * tu * tv) *
                        state.alpha;
                }
            }
            if (state.blend == VectorBlend::Normal ||
                state.blend == VectorBlend::PlusLighter) {
                for (double& channel : source) {
                    channel *= weight;
                }
                Blend(impl_->PixelAt(x, y), source, state.blend, 1.0);
            } else {
                Blend(impl_->PixelAt(x, y), source, state.blend, weight);
            }
        }
    }
    impl_->MarkDrawn(area);
}

void VectorCanvas::BeginLayer() {
    const Bounds bounds = impl_->Limit();
    impl_->states.push_back(impl_->Now());
    Impl::State& inside = impl_->Now();
    inside.alpha = 1.0;
    inside.blend = VectorBlend::Normal;
    inside.clip.bounds = bounds;
    inside.clip.mask.reset();
    Impl::Layer layer;
    layer.bounds = bounds;
    layer.pixels.assign(
        static_cast<size_t>(bounds.Width()) * bounds.Height() * 4, 0);
    impl_->layers.push_back(std::move(layer));
}

void VectorCanvas::EndLayer() {
    if (impl_->layers.empty()) {
        return;
    }
    Impl::Layer layer = std::move(impl_->layers.back());
    impl_->layers.pop_back();
    if (impl_->states.size() > 1) {
        impl_->states.pop_back();
    }
    const Impl::State& state = impl_->Now();
    // A mask-in keeps nothing where the layer is empty: all of it is laid.
    const Bounds area = (state.blend == VectorBlend::DestinationIn
                             ? layer.bounds
                             : layer.drawn.Intersect(layer.bounds))
                            .Intersect(impl_->Limit());
    for (int y = area.y0; y < area.y1; ++y) {
        for (int x = area.x0; x < area.x1; ++x) {
            const double clip = state.clip.At(x, y);
            if (clip <= 0.0) {
                continue;
            }
            const uint8_t* from =
                &layer.pixels[(static_cast<size_t>(y - layer.bounds.y0) *
                                   layer.bounds.Width() +
                               (x - layer.bounds.x0)) *
                              4];
            double source[4];
            for (int channel = 0; channel < 4; ++channel) {
                source[channel] = from[channel] / 255.0 * state.alpha;
            }
            if (state.blend == VectorBlend::Normal ||
                state.blend == VectorBlend::PlusLighter) {
                if (source[3] <= 0.0 && source[0] <= 0.0 && source[1] <= 0.0 &&
                    source[2] <= 0.0) {
                    continue;
                }
                for (double& channel : source) {
                    channel *= clip;
                }
                Blend(impl_->PixelAt(x, y), source, state.blend, 1.0);
            } else {
                Blend(impl_->PixelAt(x, y), source, state.blend, clip);
            }
        }
    }
    impl_->MarkDrawn(area);
}

std::vector<uint8_t> VectorCanvas::TakePixels() {
    std::vector<uint8_t> out = std::move(pixels_);
    pixels_.assign(static_cast<size_t>(width_) * height_ * 4, 0);
    return out;
}
