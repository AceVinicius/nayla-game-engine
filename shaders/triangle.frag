#version 450
layout(location = 0) in vec3 vertex_colour;
layout(location = 0) out vec4 pixel;

/* A back face is magenta: the front is the clockwise one (GPU-112). */
void main() {
    pixel = vec4(gl_FrontFacing ? vertex_colour : vec3(1.0, 0.0, 1.0), 1.0);
}
