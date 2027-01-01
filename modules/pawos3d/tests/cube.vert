#version 450
layout(push_constant) uniform P { mat4 m; } p;
layout(location=0) out vec3 c;
const vec3 v[8]=vec3[](vec3(-1,-1,-1),vec3(1,-1,-1),vec3(1,1,-1),vec3(-1,1,-1),vec3(-1,-1,1),vec3(1,-1,1),vec3(1,1,1),vec3(-1,1,1));
const int q[24]=int[](0,3,2,1, 4,5,6,7, 0,1,5,4, 3,7,6,2, 0,4,7,3, 1,2,6,5);
const int t[6]=int[](0,1,2,0,2,3);
const vec3 k[6]=vec3[](vec3(.10,.75,.72),vec3(.95,.60,.25),vec3(.35,.45,.95),vec3(.90,.90,.95),vec3(.80,.30,.55),vec3(.30,.80,.40));
void main(){int f=gl_VertexIndex/6;gl_Position=p.m*vec4(v[q[f*4+t[gl_VertexIndex%6]]],1);c=k[f];}
