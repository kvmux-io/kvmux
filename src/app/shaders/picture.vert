#version 440

// The picture as one rectangle. Baked to picture.vert.qsb: see README.md in this folder.

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;
layout(location = 0) out vec2 v_texcoord;

layout(std140, binding = 0) uniform Settings {
	mat4 placement; // puts the rectangle where the picture belongs in the widget
	mat4 colour;    // YUV to RGB, the offsets in its last column
	vec2 used;      // the part of the textures that holds the picture
	int mode;       // 0: RGB in plane0. 1: Y in plane0, UV in plane1. 2: Y, U and V in three planes
};

void main()
{
	v_texcoord = texcoord * used;
	gl_Position = placement * vec4(position, 0.0, 1.0);
}
