#version 450

layout(location = 0) in vec2 frag_texcoord;
layout(location = 1) in vec4 frag_color;
layout(location = 2) in vec3 frag_specular;
layout(location = 3) in float frag_fog;
layout(location = 4) flat in vec4 frag_uv_rect;
layout(location = 5) in vec3 frag_world_pos;
layout(location = 6) in vec3 frag_world_normal;
layout(location = 7) in vec4 frag_vertex_color;
layout(location = 8) in vec3 frag_obj_normal;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D guest_texture;

#ifndef GE_NO_ALPHA_TEST
#ifdef GE_NO_SPECIALIZATION
const bool kAlphaTest = true;
#else
layout(constant_id = 0) const bool kAlphaTest = true;
#endif
#endif

layout(push_constant) uniform Push {
    mat4 transform;
    vec4 viewport;       // xy: target size in PSP pixels, z: through, w: 1 fog + 2 lit + 4 enh + 8 fixSrc + 16 tmap
    vec4 texture_params; // x: texture enabled, y: texture function, z: alpha ref, w: alpha func
    vec4 uv_transform;
    vec4 view_z;
} push;

layout(set = 1, binding = 0) uniform Environment {
    vec4 ambient;
    vec4 fog;
    vec4 fog_color;
    vec4 light_position[4];
    vec4 light_direction[4];
    vec4 light_attenuation[4];
    vec4 light_spot[4];
    vec4 light_ambient[4];
    vec4 light_diffuse[4];
    vec4 light_specular[4];
    vec4 fx_camera;    // xyz: world camera pos, w: elapsed time (s)
    vec4 fx_params;    // x: refl strength, y: rain wetness, z: lighting boost, w: sun glow
    vec4 fx_blend_src; // rgb: fixed_source for dual GU_FIX blends, a: 2.0 for 2*SRC_ALPHA
    vec4 fx_texenv;    // rgb: 0xC8 TEXENV colour for GU_TFX_BLEND
} lighting;

layout(set = 1, binding = 1) uniform Object {
    mat4 world;
    mat4 tex_matrix;
    vec4 flags;
    vec4 emissive;
    vec4 material_ambient;
    vec4 material_diffuse;
    vec4 material_specular;
} object;

vec2 sharp_bilinear(vec2 uv) {
    vec2 size = vec2(textureSize(guest_texture, 0));
    vec2 texel = uv * size - 0.5;
    vec2 base = floor(texel);
    vec2 pixels_per_texel = max(1.0 / max(fwidth(texel), vec2(1e-6)), vec2(1.0));
    vec2 f = clamp((texel - base - 0.5) * pixels_per_texel + 0.5, 0.0, 1.0);
    return (base + f + 0.5) / size;
}

// Contrast-adaptive micro-sharpening for 3D textures so upscaled car decals,
// lettering, asphalt grain, and track signs stay razor-sharp at 1080p without halos.
vec4 sample_sharpened_3d(vec2 uv, float strength) {
    vec2 clamped_uv = clamp(uv, frag_uv_rect.xy, frag_uv_rect.zw);
    vec4 center = texture(guest_texture, clamped_uv);
    vec2 size = vec2(textureSize(guest_texture, 0));
    if (size.x < 32.0 || size.y < 32.0) return center;
    vec2 step_uv = 0.72 / size;
    vec3 n = texture(guest_texture, clamp(uv + vec2(0.0, -step_uv.y), frag_uv_rect.xy, frag_uv_rect.zw)).rgb;
    vec3 s = texture(guest_texture, clamp(uv + vec2(0.0, step_uv.y), frag_uv_rect.xy, frag_uv_rect.zw)).rgb;
    vec3 w = texture(guest_texture, clamp(uv + vec2(-step_uv.x, 0.0), frag_uv_rect.xy, frag_uv_rect.zw)).rgb;
    vec3 e = texture(guest_texture, clamp(uv + vec2(step_uv.x, 0.0), frag_uv_rect.xy, frag_uv_rect.zw)).rgb;
    vec3 avg = 0.25 * (n + s + w + e);
    vec3 mn = min(center.rgb, min(min(n, s), min(w, e)));
    vec3 mx = max(center.rgb, max(max(n, s), max(w, e)));
    vec3 contrast = mx - mn;
    float edge = clamp(max(contrast.r, max(contrast.g, contrast.b)) * 3.0, 0.0, 1.0);
    vec3 sharpened = center.rgb + (center.rgb - avg) * (strength * (0.45 + 0.55 * edge));
    // Clamp strictly to local neighborhood range to guarantee zero ringing or edge halos.
    center.rgb = clamp(sharpened, mn, mx);
    return center;
}

// Smooth layered procedural noise for organic clouds & road puddles.
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float value_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Smooth automotive sky-dome, crisp horizon line, organic cloud fbm, and sun
// specular reflection map (zero periodic sin/cos banding).
vec3 sample_sim_env(vec3 R, float wetness, float time) {
    float up = clamp(R.y, -1.0, 1.0);
    // Dry sunny coastal sky vs cool moody overcast sky when raining.
    vec3 sky_zenith = mix(vec3(0.10, 0.36, 0.86), vec3(0.14, 0.21, 0.32), wetness);
    vec3 sky_mid = mix(vec3(0.42, 0.72, 0.96), vec3(0.36, 0.46, 0.58), wetness);
    vec3 sky_horizon = mix(vec3(0.86, 0.93, 1.00), vec3(0.62, 0.70, 0.80), wetness);
    vec3 ground_horiz = mix(vec3(0.24, 0.27, 0.32), vec3(0.11, 0.14, 0.19), wetness);
    vec3 ground_nadir = mix(vec3(0.06, 0.07, 0.09), vec3(0.03, 0.04, 0.06), wetness);

    vec3 env;
    if (up >= 0.0) {
        vec3 upper = mix(sky_mid, sky_zenith, smoothstep(0.12, 0.78, up));
        env = mix(sky_horizon, upper, smoothstep(0.0, 0.26, up));
    } else {
        // Crisp automotive horizon transition into dark asphalt reflection below.
        env = mix(sky_horizon * 0.72, ground_horiz, smoothstep(0.0, 0.07, -up));
        env = mix(env, ground_nadir, smoothstep(0.06, 0.45, -up));
    }

    // Soft organic non-periodic clouds in the sky hemisphere.
    if (up > -0.02) {
        vec2 sky_uv = R.xz / (max(up, 0.08) + 0.28);
        float c1 = value_noise(sky_uv * 0.85 + vec2(time * 0.03, -time * 0.02));
        float c2 = value_noise(sky_uv * 2.1 + vec2(-time * 0.04, time * 0.025));
        float clouds = smoothstep(0.48, 0.82, c1 * 0.65 + c2 * 0.35) * smoothstep(0.0, 0.25, up);
        vec3 cloud_col = mix(vec3(1.00, 0.99, 0.97), vec3(0.70, 0.77, 0.86), wetness);
        env = mix(env, cloud_col, clouds * mix(0.45, 0.34, wetness));
    }

    // Primary sun / sky-break specular highlight (tracks Light 0 if enabled).
    vec3 sun_dir = lighting.light_position[0].w > 0.5 && dot(lighting.light_position[0].xyz, lighting.light_position[0].xyz) > 1e-6
        ? normalize(lighting.light_position[0].xyz)
        : normalize(vec3(0.45, 0.68, 0.58));
    if (sun_dir.y < 0.08) sun_dir = normalize(vec3(sun_dir.x, 0.55, sun_dir.z));
    float sdot = max(dot(R, sun_dir), 0.0);
    float sun_disc = pow(sdot, mix(72.0, 22.0, wetness)) * mix(0.95, 0.35, wetness);
    float sun_halo = pow(sdot, 9.0) * mix(0.22, 0.10, wetness);
    env += mix(vec3(1.0, 0.96, 0.88), vec3(0.76, 0.86, 0.98), wetness) * (sun_disc + sun_halo);
    return env;
}

// Per-pixel Blinn-Phong evaluation of the PSP GE's 4 lights, with dual-lobe
// automotive clearcoat highlights, metallic basecoat sheen, sky/ground
// hemisphere bounce, and upward wet-road bounce light when lighting boost is on.
void light_fragment(vec3 normal, vec3 view_dir, bool has_vn, bool lighting_boost,
                    float wetness, out vec4 color, out vec3 separate_specular) {
    int mask = int(object.flags.w + 0.5);
    bool has_color = object.flags.y > 0.5;
    vec4 ambient_material = (has_color && (mask & 1) != 0) ? frag_vertex_color : object.material_ambient;
    vec3 diffuse_material = (has_color && (mask & 2) != 0) ? frag_vertex_color.rgb : object.material_diffuse.rgb;
    vec3 specular_material = (has_color && (mask & 4) != 0) ? frag_vertex_color.rgb : object.material_specular.rgb;
    float power = max(object.emissive.w, 1.0);

    vec3 hemi_tint = vec3(1.0);
    if (lighting_boost && has_vn) {
        float hemi = clamp(normal.y * 0.5 + 0.5, 0.0, 1.0);
        // Cool sky fill from above, richer dark ground shadow below (shifts cooler in rain).
        vec3 sky_fill = mix(vec3(1.10, 1.06, 0.99), vec3(0.96, 1.04, 1.14), wetness);
        vec3 ground_fill = mix(vec3(0.84, 0.89, 0.99), vec3(0.78, 0.86, 0.98), wetness);
        hemi_tint = mix(ground_fill, sky_fill, hemi);
    }
    vec3 sum = object.emissive.rgb + lighting.ambient.rgb * ambient_material.rgb * hemi_tint;
    vec3 specular = vec3(0.0);
    vec3 key_light_color = vec3(0.0);
    vec3 spec_view = lighting_boost ? view_dir : vec3(0.0, 0.0, 1.0);

    for (int i = 0; i < 4; ++i) {
        if (lighting.light_position[i].w < 0.5) continue;
        int type = int(lighting.light_direction[i].w + 0.5);
        int kind = int(lighting.light_attenuation[i].w + 0.5);
        vec3 to_light = lighting.light_position[i].xyz;
        float scale = 1.0;
        if (type != 0) {
            to_light -= frag_world_pos;
            float distance = length(to_light);
            vec3 k = lighting.light_attenuation[i].xyz;
            scale = clamp(1.0 / max(k.x + k.y * distance + k.z * distance * distance, 1e-20), 0.0, 1.0);
        }
        to_light = dot(to_light, to_light) > 0.0 ? normalize(to_light) : vec3(0.0, 0.0, 1.0);
        if (type == 2) {
            vec3 axis = lighting.light_direction[i].xyz;
            axis = dot(axis, axis) > 0.0 ? normalize(axis) : vec3(0.0, 0.0, 1.0);
            float angle = dot(axis, -to_light);
            scale *= angle >= lighting.light_spot[i].y ? pow(max(angle, 0.0), lighting.light_spot[i].x) : 0.0;
        }
        float n_dot_l = dot(normal, to_light);
        float diffuse = max(n_dot_l, 0.0);
        if (kind == 2) diffuse = pow(diffuse, power);
        sum += (lighting.light_ambient[i].rgb * ambient_material.rgb * hemi_tint +
                lighting.light_diffuse[i].rgb * diffuse_material * diffuse) * scale;
        key_light_color += lighting.light_diffuse[i].rgb * (diffuse * scale);

        if (n_dot_l > 0.0) {
            vec3 half_vector = normalize(to_light + spec_view);
            float ndh = max(dot(normal, half_vector), 0.0);
            if (kind == 1) {
                float base_spec = pow(ndh, power);
                // Dual-lobe glossy automotive clearcoat: tighter & brighter when wet.
                float coat_exp = min(power * 3.2 + mix(32.0, 64.0, wetness), 200.0);
                float coat_spec = lighting_boost ? pow(ndh, coat_exp) * mix(0.58, 0.82, wetness) : 0.0;
                float broad_flake = lighting_boost ? pow(ndh, max(power * 0.45, 6.0)) * 0.14 : 0.0;
                specular += lighting.light_specular[i].rgb * specular_material * base_spec * scale;
                specular += (lighting.light_diffuse[i].rgb * 0.55 + lighting.light_specular[i].rgb * 0.45) *
                            (coat_spec + broad_flake * diffuse_material) * scale;
            } else if (lighting_boost && has_vn) {
                // Even diffuse-only GE lights (like RR2's sun/tunnel lights) cast crisp
                // clearcoat glints across curved car paint panels.
                float coat_exp = mix(42.0, 84.0, wetness);
                float coat_glint = pow(ndh, coat_exp) * mix(0.32, 0.48, wetness);
                float broad_sheen = pow(ndh, 10.0) * 0.08;
                specular += lighting.light_diffuse[i].rgb * (coat_glint + broad_sheen) * scale;
            }
        }
    }

    if (lighting_boost && has_vn) {
        float ndv = max(dot(normal, view_dir), 0.0);
        float fresnel = pow(1.0 - ndv, mix(3.4, 2.7, wetness));
        vec3 scene_tint = max(lighting.ambient.rgb + key_light_color, vec3(0.08));
        // Rim clearcoat sheen along curved fenders, roof rails and pillars.
        specular += scene_tint * (0.14 + 0.12 * wetness) * fresnel * (0.55 + 0.45 * specular_material);
        // Upward wet-road & puddle bounce light illuminating lower doors and bumpers.
        float under_bounce = smoothstep(0.32, -0.50, normal.y);
        vec3 bounce_col = mix(scene_tint * vec3(0.85, 0.90, 0.98), scene_tint * vec3(0.76, 0.88, 1.05), wetness);
        sum += bounce_col * diffuse_material * under_bounce * (0.07 + 0.14 * wetness);
    }

    float alpha = lighting.ambient.a * ambient_material.a;
    if (object.material_diffuse.w > 0.5) {
        separate_specular = specular;
    } else {
        sum += specular;
        separate_specular = vec3(0.0);
    }
    color = vec4(max(sum, vec3(0.0)), clamp(alpha, 0.0, 1.0));
}

// Soft highlight shoulder so intense per-pixel specular glints roll off
// smoothly instead of clipping individual RGB channels harshly.
vec3 soft_highlight_rolloff(vec3 c) {
    float peak = max(c.r, max(c.g, c.b));
    if (peak <= 0.88) return c;
    float excess = peak - 0.88;
    float compressed = 0.88 + 0.12 * (excess / (excess + 0.18));
    return c * (compressed / peak);
}

void main() {
    int enables = int(push.viewport.w + 0.5);
    bool is_3d = push.viewport.z < 0.5;
    bool enhanced = is_3d && ((enables & 4) != 0);
    bool per_pixel_lit = enhanced && ((enables & 2) != 0);

    float refl_strength = enhanced ? lighting.fx_params.x : 0.0;
    float wetness = enhanced ? lighting.fx_params.y : 0.0;
    bool lighting_boost = enhanced && lighting.fx_params.z > 0.5;
    bool sun_glow = enhanced && lighting.fx_params.w > 0.5;
    float time = lighting.fx_camera.w;

    vec3 to_cam = lighting.fx_camera.xyz - frag_world_pos;
    float cam_dist2 = dot(to_cam, to_cam);
    vec3 view_dir = cam_dist2 > 1e-6 ? to_cam * inversesqrt(cam_dist2) : vec3(0.0, 0.0, 1.0);

    float vn_len2 = dot(frag_world_normal, frag_world_normal);
    bool has_vn = vn_len2 > 1e-4;
    vec3 normal = vec3(0.0, 1.0, 0.0);
    if (has_vn) {
        normal = frag_world_normal * inversesqrt(vn_len2);
    } else if (enhanced) {
        vec3 gn = cross(dFdx(frag_world_pos), dFdy(frag_world_pos));
        float gn_len2 = dot(gn, gn);
        if (gn_len2 > 1e-10) {
            normal = gn * inversesqrt(gn_len2);
            if (dot(normal, view_dir) < 0.0) normal = -normal;
        }
    }

    vec4 color = frag_color;
    vec3 spec = frag_specular;
    if (per_pixel_lit) {
        light_fragment(normal, view_dir, has_vn, lighting_boost, wetness, color, spec);
    }

    bool is_tmap = (enables & 16) != 0;
    if (push.texture_params.x > 0.5) {
        vec2 sample_uv = frag_texcoord;
        // Per-pixel normal-mapped environment reflection for smooth curved car
        // windows & chrome instead of vertex-warped PS1 interpolation.
        if (enhanced && is_tmap) {
            int tmap = int(object.flags.z + 0.5);
            int map_mode = tmap & 3;
            int proj_mode = (tmap >> 2) & 3;
            if (map_mode == 1 && (proj_mode == 2 || proj_mode == 3)) {
                // proj_mode == 2 is GU_NORMALIZED_NORMAL; proj_mode == 3 is raw
                // GU_NORMAL (e.g. Ridge Racer 2 stores length-0.5 normals so
                // tex_matrix * n + (0.5, 0.5) maps cleanly into [0, 1]).
                vec3 on = frag_obj_normal;
                if (proj_mode == 2) {
                    float on_len2 = dot(on, on);
                    on = on_len2 > 1e-8 ? on * inversesqrt(on_len2) : vec3(0.0, 0.0, 1.0);
                }
                vec3 uvw = (object.tex_matrix * vec4(on, 1.0)).xyz;
                vec2 mapped = abs(uvw.z) > 1e-6 ? (uvw.xy / uvw.z) : uvw.xy;
                sample_uv = mapped * push.uv_transform.xy + push.uv_transform.zw;
            }
        }
        vec4 texel;
        if (push.texture_params.x > 1.5) {
            vec2 uv = sharp_bilinear(sample_uv);
            texel = texture(guest_texture, clamp(uv, frag_uv_rect.xy, frag_uv_rect.zw));
        } else if (enhanced && sun_glow && !is_tmap) {
            texel = sample_sharpened_3d(sample_uv, has_vn ? 0.72 : 0.34);
        } else {
            texel = texture(guest_texture, clamp(sample_uv, frag_uv_rect.xy, frag_uv_rect.zw));
        }
        int tfx_packed = int(push.texture_params.y + 0.5);
        int function = tfx_packed & 7;
        bool tcc_rgba = (tfx_packed & 8) != 0;
        bool color_double = (tfx_packed & 16) != 0;
        if (function == 0) {          // modulate
            color.rgb *= texel.rgb;
            if (tcc_rgba) color.a *= texel.a;
        } else if (function == 1) {   // decal
            color.rgb = tcc_rgba ? mix(color.rgb, texel.rgb, texel.a) : texel.rgb;
        } else if (function == 2) {   // blend (GU_TFX_BLEND mixes with 0xC8 TEXENV)
            color.rgb = mix(color.rgb, lighting.fx_texenv.rgb, texel.rgb);
            if (tcc_rgba) color.a *= texel.a;
        } else if (function == 4) {   // add
            color.rgb += texel.rgb;
            if (tcc_rgba) color.a *= texel.a;
        } else {                      // replace and everything else
            color.rgb = texel.rgb;
            if (tcc_rgba) color.a = texel.a;
        }
        if (color_double) color.rgb *= 2.0;
    }

    // 1) Natural glossy clearcoat reflections bouncing off 3D car paint, windows,
    //    and chrome, automatically tinted by the live scene lighting so daylight
    //    sky reflects outdoors while warm amber tunnel lights reflect underground.
    if (enhanced && has_vn && refl_strength > 0.01) {
        // Subtle flowing rainwater film micro-perturbation across car paint when raining.
        vec3 refl_n = normal;
        if (wetness > 0.01 && !is_tmap) {
            vec2 car_uv = frag_world_pos.xz * 0.035 + vec2(0.0, -time * 1.4);
            float b0 = value_noise(car_uv * 2.2);
            float b1 = value_noise(car_uv * 2.2 + vec2(3.7, 1.9));
            vec3 bead = vec3((b0 - 0.5) * 0.045, 0.0, (b1 - 0.5) * 0.045) * wetness * smoothstep(0.15, 0.85, normal.y);
            refl_n = normalize(normal + bead);
        }
        vec3 R = reflect(-view_dir, refl_n);
        float ndv = clamp(dot(refl_n, view_dir), 0.0, 1.0);
        float luma = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
        if (is_tmap) {
            // Enrich RR2's real-time 64x64 live world envmap pass with sharper
            // glossy clearcoat response while keeping dark tunnels faithful.
            float fresnel = 0.14 + 0.86 * pow(1.0 - ndv, mix(2.9, 2.3, wetness));
            vec3 env = sample_sim_env(R, wetness, time);
            float env_gate = smoothstep(0.025, 0.14, luma);
            float wet_pop = 1.0 + (0.28 + 0.24 * wetness) * refl_strength * env_gate;
            color.rgb *= wet_pop;
            float sheen = clamp(fresnel * refl_strength * (0.22 + 0.12 * wetness) * env_gate, 0.0, 0.36);
            color.rgb = mix(color.rgb, max(color.rgb, env * max(luma * 1.55, 0.12)), sheen);
        } else {
            // Derive live environment brightness/color from the active GE lights so
            // outdoor sunlight, sunset, and dark amber tunnels all bounce naturally.
            vec3 scene_light = lighting.ambient.rgb;
            for (int i = 0; i < 4; ++i) {
                if (lighting.light_position[i].w > 0.5) scene_light += lighting.light_diffuse[i].rgb;
            }
            float scene_luma = dot(scene_light, vec3(0.2126, 0.7152, 0.0722));
            vec3 env_tint = scene_luma > 0.04
                ? mix(vec3(1.0), scene_light / max(scene_luma, 0.25), 0.65) * clamp(scene_luma * 1.15, 0.18, 1.15)
                : vec3(0.32, 0.26, 0.18);

            float fresnel = mix(0.06, 0.11, wetness) + mix(0.94, 0.89, wetness) * pow(1.0 - ndv, mix(3.4, 2.6, wetness));
            vec3 env = sample_sim_env(R, wetness, time) * env_tint;
            // Upward wet-puddle sky reflection bouncing off the lower glossy flanks of the car.
            float lower_flank = smoothstep(0.28, -0.35, refl_n.y) * wetness;
            vec3 puddle_bounce = sample_sim_env(vec3(R.x, abs(R.y) * 0.65 + 0.15, R.z), wetness, time) * env_tint * 0.55;
            env = mix(env, max(env, puddle_bounce), lower_flank * 0.55);

            float paint_mask = smoothstep(0.025, 0.16, luma + 0.05);
            float wet_gloss = 1.0 + wetness * 0.42;
            float amount = clamp(fresnel * refl_strength * 0.34 * wet_gloss * paint_mask, 0.0, 0.58);
            // Clearcoat bounce preserves the underlying paint saturation while layering crisp specular env.
            color.rgb = mix(color.rgb, env, amount * 0.82) + env * (amount * 0.24);
        }
    }

    // 2) Wet road puddles, animated raindrop ripples, mirror sky/horizon & tunnel-light
    //    reflections, and cool stormy atmosphere during rain.
    if (enhanced && wetness > 0.01 && !has_vn) {
        // Camera-oriented geometric normal has +Y > 0.72 for all upward-facing road
        // and ground surfaces (even uphill to the horizon), and -Y for overpass
        // ceilings and the sky dome.
        bool is_ground = normal.y > 0.72;
        if (is_ground) {
            float luma = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
            float sat = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));
            // Detect warm golden tunnel-lit asphalt vs cool daylight outdoor asphalt.
            float tunnel_warmth = smoothstep(1.16, 1.62, color.r / max(color.b, 0.04)) * smoothstep(0.46, 0.14, luma);
            // Asphalt & concrete are low-saturation outdoors (and warm amber inside tunnels).
            float asphalt_mask = max(smoothstep(0.24, 0.08, sat), tunnel_warmth * 0.88) *
                                 smoothstep(0.015, 0.09, luma + 0.04);

            // World-XZ organic puddle field, multi-octave filtered via fwidth() so distant
            // surfaces and horizons never alias or shimmer.
            vec2 wp = frag_world_pos.xz;
            float fp = length(fwidth(wp));
            float coarse_fade = smoothstep(2800.0, 300.0, fp);
            float med_fade = smoothstep(900.0, 75.0, fp);
            float fine_fade = smoothstep(260.0, 18.0, fp);
            float p_coarse = mix(0.5, value_noise(wp * 0.00028 + vec2(3.1, 7.4)), coarse_fade);
            float p_med = mix(0.5, value_noise(wp * 0.00095 + vec2(11.7, 2.3)), med_fade);
            float p_fine = mix(0.5, value_noise(wp * 0.0034 + vec2(5.2, 1.9)), fine_fade);
            float puddle_val = p_coarse * 0.56 + p_med * 0.34 + p_fine * 0.10;
            // Distinct glossy puddles with smooth wet transitions into damp asphalt.
            float puddle = smoothstep(0.50 - 0.16 * wetness, 0.68 - 0.10 * wetness, puddle_val) * asphalt_mask;

            // Animated raindrop impact ripples inside near outdoor puddles (muted under tunnels).
            float rip_fade = smoothstep(160.0, 10.0, fp) * wetness * (0.20 + 0.80 * puddle) *
                             asphalt_mask * (1.0 - tunnel_warmth * 0.85);
            vec2 rip_cell = floor(wp * 0.012);
            vec2 rip_local = fract(wp * 0.012) - 0.5;
            float rip_seed = hash21(rip_cell);
            float rip_phase = fract(time * (1.35 + rip_seed * 0.85) + rip_seed * 6.28);
            float rip_dist = length(rip_local);
            float ring = sin((rip_dist - rip_phase * 0.48) * 34.0) *
                         exp(-abs(rip_dist - rip_phase * 0.48) * 14.0) * (1.0 - rip_phase);
            vec2 ring_dir = rip_dist > 1e-4 ? rip_local / rip_dist : vec2(0.0);
            float r0 = value_noise(wp * 0.0065 + vec2(time * 0.85, -time * 1.10)) - 0.5;
            float r1 = value_noise(wp * 0.0065 + vec2(-time * 0.95 + 4.3, time * 0.75 + 2.1)) - 0.5;
            vec2 pert = (vec2(r0, r1) * 0.048 + ring_dir * ring * 0.085) * rip_fade;
            vec3 wet_n = normalize(vec3(pert.x, 1.0, pert.y));

            // Wet asphalt darkens into rich, deep charcoal while puddles stay mirror-dark.
            float darken = mix(1.0, 0.54 - 0.16 * puddle, wetness * (0.22 + 0.78 * asphalt_mask));
            color.rgb *= darken;

            // Mirror-like Fresnel sky, horizon, and overhead light reflection across puddles.
            vec3 R = reflect(-view_dir, wet_n);
            float ndv = clamp(dot(wet_n, view_dir), 0.0, 1.0);
            float fresnel = mix(0.06, 0.16, puddle) + mix(0.94, 0.84, puddle) * pow(1.0 - ndv, mix(3.4, 2.3, puddle));
            vec3 outdoor_env = sample_sim_env(R, wetness, time) * vec3(0.84, 0.90, 0.98);
            // Warm overhead tunnel lamp pools reflected on damp tunnel asphalt & puddles.
            float lamp_streak = pow(max(0.0, 1.0 - abs(R.x) * 2.2), 3.0) *
                                (0.45 + 0.55 * value_noise(wp * 0.0012 + vec2(0.0, 1.5)));
            vec3 tunnel_env = vec3(0.42, 0.29, 0.13) * (0.45 + 1.35 * lamp_streak);
            vec3 road_env = mix(outdoor_env, tunnel_env, tunnel_warmth);

            float eff_refl = max(refl_strength, 0.72);
            float road_refl = clamp(fresnel * wetness * eff_refl * (0.22 + 0.62 * puddle) *
                                        (0.15 + 0.85 * asphalt_mask),
                                    0.0, 0.74);
            color.rgb = mix(color.rgb, road_env, road_refl);
            // Crisp specular highway sheen glint inside standing puddles.
            float sheen = pow(clamp(1.0 - abs(R.y - 0.14) * 3.2, 0.0, 1.0), 4.0);
            color.rgb += road_env * (road_refl * (0.22 + 0.25 * sheen) * puddle);
        } else {
            // Cool overcast storm tint on sky dome and damp buildings/barriers.
            float sky_blue = smoothstep(0.05, 0.35, color.b - color.r);
            float luma = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
            vec3 storm_sky = vec3(luma * 0.66, luma * 0.74, luma * 0.84);
            color.rgb = mix(color.rgb, storm_sky, sky_blue * wetness * 0.64);
            color.rgb *= mix(1.0, 0.88, wetness * (1.0 - sky_blue * 0.5));
        }
    }

    if (enhanced && sun_glow) {
        color.rgb = soft_highlight_rolloff(color.rgb + spec);
        // Vivid daylight vibrance (toned down during rain for moody storm lighting).
        float luma = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
        float sat = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));
        float vibrance = mix(0.09, 0.02, wetness) * (1.0 - sat);
        color.rgb = clamp(mix(vec3(luma), color.rgb, 1.0 + vibrance), 0.0, 1.0);
    } else {
        color.rgb = min(color.rgb + spec, vec3(1.0));
    }

    if ((enables & 1) != 0) {
        vec3 fog_c = mix(lighting.fog_color.rgb, vec3(0.36, 0.44, 0.54), wetness * 0.68);
        float fog_f = clamp(frag_fog, 0.0, 1.0);
        // Slightly denser atmospheric mist in heavy rain.
        if (wetness > 0.01) fog_f = pow(fog_f, 1.0 + wetness * 0.45);
        color.rgb = mix(fog_c, color.rgb, fog_f);
    }

#ifndef GE_NO_ALPHA_TEST
    if (kAlphaTest) {
        int alpha_function = int(push.texture_params.w + 0.5);
        float reference = push.texture_params.z / 255.0;
        float alpha = color.a;
        bool passed = true;
        if (alpha_function == 0) passed = false;      // GU_NEVER
        else if (alpha_function == 1) passed = true;  // GU_ALWAYS
        else if (alpha_function == 2) passed = abs(alpha - reference) < 0.002;
        else if (alpha_function == 3) passed = abs(alpha - reference) >= 0.002;
        else if (alpha_function == 4) passed = alpha < reference;
        else if (alpha_function == 5) passed = alpha <= reference;
        else if (alpha_function == 6) passed = alpha > reference;
        else if (alpha_function == 7) passed = alpha >= reference;
        if (!passed) discard;
    }
#endif

    // Exact source scaling for dual GU_FIX blends (rgb) and 2*SRC_ALPHA blend factors (a).
    if ((enables & 8) != 0) {
        color.rgb *= lighting.fx_blend_src.rgb;
        color.a = min(color.a * lighting.fx_blend_src.a, 1.0);
    }

    out_color = color;
}
