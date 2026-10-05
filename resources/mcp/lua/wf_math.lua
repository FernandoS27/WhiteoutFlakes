-- wf.math (MCP_SERVER_PLAN.md N8): vectors, quaternions, matrices and Euler
-- angles in the tools' conventions -- +X forward, +Y left, +Z up; a quaternion
-- {x, y, z, w}; Euler XYZ in degrees, about X, then the fixed Y, then the fixed
-- Z (q = qz * qy * qx), as every tool reads `rotate`. Plain arrays in and out,
-- so a result goes straight into a command.

local m = {}
local sqrt, sin, cos, atan, asin, abs = math.sqrt, math.sin, math.cos, math.atan, math.asin, math.abs
local rad, deg = math.pi / 180, 180 / math.pi

-- ---- vec3: {x, y, z} ----

function m.add(a, b) return {a[1] + b[1], a[2] + b[2], a[3] + b[3]} end
function m.sub(a, b) return {a[1] - b[1], a[2] - b[2], a[3] - b[3]} end
function m.scale(a, s) return {a[1] * s, a[2] * s, a[3] * s} end
function m.dot(a, b) return a[1] * b[1] + a[2] * b[2] + a[3] * b[3] end
function m.cross(a, b)
  return {a[2] * b[3] - a[3] * b[2], a[3] * b[1] - a[1] * b[3], a[1] * b[2] - a[2] * b[1]}
end
function m.length(a) return sqrt(m.dot(a, a)) end
function m.distance(a, b) return m.length(m.sub(a, b)) end
function m.normalize(a)
  local n = m.length(a)
  if n == 0 then return {0, 0, 0} end
  return m.scale(a, 1 / n)
end
function m.lerp(a, b, t) return m.add(a, m.scale(m.sub(b, a), t)) end

-- ---- quat: {x, y, z, w} ----

function m.quat_identity() return {0, 0, 0, 1} end

function m.quat_mul(a, b)
  return {
    a[4] * b[1] + a[1] * b[4] + a[2] * b[3] - a[3] * b[2],
    a[4] * b[2] - a[1] * b[3] + a[2] * b[4] + a[3] * b[1],
    a[4] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[4],
    a[4] * b[4] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
  }
end

function m.quat_conjugate(q) return {-q[1], -q[2], -q[3], q[4]} end

function m.quat_normalize(q)
  local n = sqrt(q[1] * q[1] + q[2] * q[2] + q[3] * q[3] + q[4] * q[4])
  if n == 0 then return {0, 0, 0, 1} end
  return {q[1] / n, q[2] / n, q[3] / n, q[4] / n}
end

--- A turn of degrees about axis.
function m.quat_axis_angle(axis, degrees)
  local a = m.normalize(axis)
  local h = degrees * rad / 2
  local s = sin(h)
  return {a[1] * s, a[2] * s, a[3] * s, cos(h)}
end

--- v turned by q.
function m.rotate(q, v)
  local p = m.quat_mul(m.quat_mul(q, {v[1], v[2], v[3], 0}), m.quat_conjugate(q))
  return {p[1], p[2], p[3]}
end

--- Euler XYZ degrees to a quaternion, as the tools read rotate.
function m.quat_from_euler(e)
  local cx, sx = cos(e[1] * rad / 2), sin(e[1] * rad / 2)
  local cy, sy = cos(e[2] * rad / 2), sin(e[2] * rad / 2)
  local cz, sz = cos(e[3] * rad / 2), sin(e[3] * rad / 2)
  return {
    sx * cy * cz - cx * sy * sz,
    cx * sy * cz + sx * cy * sz,
    cx * cy * sz - sx * sy * cz,
    cx * cy * cz + sx * sy * sz,
  }
end

--- A quaternion to Euler XYZ degrees, as pose_query reports rotations.
function m.euler_from_quat(q)
  local x, y, z, w = q[1], q[2], q[3], q[4]
  local s = 2 * (w * y - z * x)
  if s > 1 then s = 1 elseif s < -1 then s = -1 end
  return {
    atan(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)) * deg,
    asin(s) * deg,
    atan(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)) * deg,
  }
end

--- The shortest turn taking direction a to direction b.
function m.quat_between(a, b)
  a, b = m.normalize(a), m.normalize(b)
  local d = m.dot(a, b)
  if d > 0.999999 then return {0, 0, 0, 1} end
  if d < -0.999999 then
    local axis = m.cross({1, 0, 0}, a)
    if m.length(axis) < 1e-6 then axis = m.cross({0, 1, 0}, a) end
    return m.quat_axis_angle(axis, 180)
  end
  local c = m.cross(a, b)
  return m.quat_normalize({c[1], c[2], c[3], 1 + d})
end

function m.slerp(a, b, t)
  local d = a[1] * b[1] + a[2] * b[2] + a[3] * b[3] + a[4] * b[4]
  if d < 0 then
    b = {-b[1], -b[2], -b[3], -b[4]}
    d = -d
  end
  if d > 0.9995 then
    return m.quat_normalize({a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t,
                             a[3] + (b[3] - a[3]) * t, a[4] + (b[4] - a[4]) * t})
  end
  local theta = math.acos(d)
  local sa, sb = sin((1 - t) * theta) / sin(theta), sin(t * theta) / sin(theta)
  return {a[1] * sa + b[1] * sb, a[2] * sa + b[2] * sb, a[3] * sa + b[3] * sb, a[4] * sa + b[4] * sb}
end

-- ---- mat4: 16 numbers, rows, row vectors (p' = p * M), translation in 13-15 ----

function m.mat4_identity() return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1} end

--- Scale, then turn, then move: what a node's translate, rotate and scale make.
function m.mat4_compose(t, q, s)
  s = s or {1, 1, 1}
  local x, y, z, w = q[1], q[2], q[3], q[4]
  local r = {
    1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
    2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
    2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y),
  }
  return {
    r[1] * s[1], r[2] * s[1], r[3] * s[1], 0,
    r[4] * s[2], r[5] * s[2], r[6] * s[2], 0,
    r[7] * s[3], r[8] * s[3], r[9] * s[3], 0,
    t[1], t[2], t[3], 1,
  }
end

function m.mat4_mul(a, b)
  local out = {}
  for r = 0, 3 do
    for c = 1, 4 do
      local v = 0
      for k = 1, 4 do v = v + a[r * 4 + k] * b[(k - 1) * 4 + c] end
      out[r * 4 + c] = v
    end
  end
  return out
end

function m.transform_point(mat, p)
  return {
    p[1] * mat[1] + p[2] * mat[5] + p[3] * mat[9] + mat[13],
    p[1] * mat[2] + p[2] * mat[6] + p[3] * mat[10] + mat[14],
    p[1] * mat[3] + p[2] * mat[7] + p[3] * mat[11] + mat[15],
  }
end

function m.near(a, b, eps)
  eps = eps or 1e-4
  if type(a) == "number" then return abs(a - b) <= eps end
  for i = 1, #a do
    if abs(a[i] - b[i]) > eps then return false end
  end
  return true
end

return m
