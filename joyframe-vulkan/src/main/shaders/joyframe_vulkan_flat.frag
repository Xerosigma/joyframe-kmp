#version 450
layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 uv;
layout(location=0) out vec4 outColor;
layout(set=1,binding=0) uniform sampler2D albedoTexture;
layout(set=0,binding=0,std140) uniform Frame {
    mat4 viewProjection;
    vec4 eye; vec4 ambient; vec4 keyDirection; vec4 keyColor;
    vec4 fillDirection; vec4 fillColor; vec4 fogColor; vec4 fogParams;
} frame;
layout(push_constant) uniform Draw {
    mat4 model;
    vec4 color;
    vec4 emissiveFlash;
    vec4 material;
} pc;

vec3 safeNormalize(vec3 v) { return v * inversesqrt(max(dot(v,v),1e-20)); }
float sat(float v) { return clamp(v,0.0,1.0); }
void main() {
    vec4 base = pc.color * texture(albedoTexture, uv);
    base.rgb = mix(base.rgb,vec3(1.0),pc.emissiveFlash.a);
    vec3 n = safeNormalize(worldNormal);
    vec3 l = safeNormalize(-frame.keyDirection.xyz);
    vec3 f = safeNormalize(-frame.fillDirection.xyz);
    vec3 viewDelta = frame.eye.xyz - worldPosition;
    vec3 v = safeNormalize(viewDelta);
    const float wrap = 0.26;
    float key = sat((dot(n,l)+wrap)/(1.0+wrap));
    float fill = sat((dot(n,f)+wrap)/(1.0+wrap));
    float rough = pc.material.x;
    float metallic = pc.material.y;
    float spec = pow(sat(dot(n,safeNormalize(l+v))),mix(110.0,6.0,rough))*(1.0-rough);
    vec3 color = base.rgb*(frame.ambient.rgb+frame.keyColor.rgb*key+frame.fillColor.rgb*fill);
    color += mix(vec3(1.0),base.rgb,metallic)*frame.keyColor.rgb*spec*mix(0.35,0.9,metallic);
    color = 1.0-exp(-max(color,vec3(0.0)));
    float luma = dot(color,vec3(0.2126,0.7152,0.0722));
    color = clamp(vec3(luma)+(color-vec3(luma))*1.24,0.0,1.0);
    color = mix(color,smoothstep(vec3(0.0),vec3(1.0),color),0.20);
    color += pc.emissiveFlash.rgb;
    float fog = sat((length(viewDelta)-frame.fogParams.x)/max(frame.fogParams.y-frame.fogParams.x,1.0));
    color = mix(color,frame.fogColor.rgb,fog);
    if(pc.material.z>0.5) {
        float rim = 1.0-sat(abs(dot(n,v)));
        rim *= rim;
        color = mix(color,vec3(0.90,0.99,1.0),sat(rim*1.25));
        base.a *= mix(0.05,0.78,rim);
    }
    outColor = vec4(color,base.a);
}
