#version 440

// Baked to picture.frag.qsb: see README.md in this folder.

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Settings {
	mat4 placement;
	mat4 colour;
	vec2 used;
	int mode;
};
layout(binding = 1) uniform sampler2D plane0;
layout(binding = 2) uniform sampler2D plane1;
layout(binding = 3) uniform sampler2D plane2;

void main()
{
	if (mode == 0) {
		fragColor = vec4(texture(plane0, v_texcoord).rgb, 1.0);
		return;
	}
	vec3 yuv;
	yuv.x = texture(plane0, v_texcoord).r;
	if (mode == 1) {
		yuv.yz = texture(plane1, v_texcoord).rg;
	} else {
		yuv.y = texture(plane1, v_texcoord).r;
		yuv.z = texture(plane2, v_texcoord).r;
	}
	fragColor = vec4((colour * vec4(yuv, 1.0)).rgb, 1.0);
}
