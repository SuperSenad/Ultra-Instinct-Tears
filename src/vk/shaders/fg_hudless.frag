#version 450
#extension GL_EXT_samplerless_texture_functions : require
// [UIT 0574] frame generation's picture before the HUD (vk_fg.cpp vk_fg_hudless): the game's float picture, pixel for pixel, into
// an R8G8B8A8_SRGB target. The target's own sRGB encode rounds as the game's last draw does, so outside the HUD the bytes are the
// same. From totk-pc-recomp (MIT), runtime/shaders/fg_hudless.frag.
layout(location = 0) out vec4 color;
layout(binding = 0) uniform texture2D pic;
void main() { color = vec4(texelFetch(pic, ivec2(gl_FragCoord.xy), 0).rgb, 1.0); }
