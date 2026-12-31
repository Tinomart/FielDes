#version 150

// The lines of the bounds box, drawn flat.  (They went through the whole viewport shader basic.frag, compiled once more just for them, which the first start after an update paid with many seconds)
uniform vec4 color_mul;
uniform vec4 color_add;

in vec4 frag_color;
out vec4 fragColor;

void main()
{
    fragColor = frag_color * color_mul + color_add;
}
