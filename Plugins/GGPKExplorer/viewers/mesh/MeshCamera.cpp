#include "MeshCamera.h"

namespace GGPKExp {

void MeshCamera::Reset() {
    m_yaw       = 3.1415927f;
    m_pitch     = 0.0f;
    m_distance  = 200.0f;
    m_targetX   = 0.0f;
    m_targetY   = 0.0f;
    m_targetZ   = 0.0f;
    m_rotating  = false;
    m_panning   = false;
}

void MeshCamera::FitToBounds(const float bboxMin[3], const float bboxMax[3]) {
    m_targetX = 0.5f * (bboxMin[0] + bboxMax[0]);
    m_targetY = 0.5f * (bboxMin[1] + bboxMax[1]);
    m_targetZ = 0.5f * (bboxMin[2] + bboxMax[2]);

    const float dx = bboxMax[0] - bboxMin[0];
    const float dy = bboxMax[1] - bboxMin[1];
    const float dz = bboxMax[2] - bboxMin[2];
    float maxDim = dx;
    if (dy > maxDim) maxDim = dy;
    if (dz > maxDim) maxDim = dz;
    if (maxDim < 1.0f) maxDim = 1.0f;

    // With the 45 degree field of view the largest side fills about 2/3 of the height.
    m_distance = maxDim * 1.8f;

    m_yaw   = 3.1415927f;
    m_pitch = 0.0f;

    m_rotating = false;
    m_panning  = false;
}

void MeshCamera::ProcessInput() {
    const bool hovered = ImGui::IsItemHovered();
    // MouseDelta is 0 while the mouse has no position (the host reports none over a window
    // shown outside the game): the drag waits there instead of jumping by that "position".
    const ImVec2 delta = ImGui::GetIO().MouseDelta;

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_rotating = true;
    } else if (m_rotating) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // Not clamped: BuildViewMatrix turns the up vector past the poles.
            m_yaw   -= delta.x * 0.005f;
            m_pitch += delta.y * 0.005f;
        } else {
            m_rotating = false;
        }
    }

    // Not while the left button turns the view.
    if (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
                    ImGui::IsMouseClicked(ImGuiMouseButton_Middle))) {
        m_panning = true;
    } else if (m_panning) {
        const bool stillDown = ImGui::IsMouseDown(ImGuiMouseButton_Right) ||
                               ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        if (!stillDown) {
            m_panning = false;
        } else if (!m_rotating) {
            const float panScale = m_distance * 0.0015f;

            const float cp = std::cos(m_pitch);
            const float sp = std::sin(m_pitch);
            const float cy = std::cos(m_yaw);
            const float sy = std::sin(m_yaw);

            // The screen's axes in the world, with forward = eye to target =
            // (-sin(yaw)*cos(pitch), -cos(yaw)*cos(pitch), sin(pitch)):
            // right = forward x (0, 0, -1), normalized; up = right x forward.
            const float rx = cy, ry = -sy;

            const float ux = -sy * sp, uy = -cy * sp, uz = -cp;

            m_targetX -= (delta.x * rx + delta.y * ux) * panScale;
            m_targetY -= (delta.x * ry + delta.y * uy) * panScale;
            m_targetZ -= (               delta.y * uz) * panScale;
        }
    }

    if (hovered) {
        float scroll = ImGui::GetIO().MouseWheel;
        if (scroll != 0.0f) {
            float factor = 1.0f - scroll * 0.08f;
            if (factor < 0.5f) factor = 0.5f;
            if (factor > 2.0f) factor = 2.0f;
            m_distance *= factor;
            if (m_distance < 0.01f) m_distance = 0.01f;
        }
    }
}

void MeshCamera::GetEyePosition(float& x, float& y, float& z) const {
    // yaw 0     the eye is on the +Y side and sees the model's back
    // yaw pi    on the -Y side: the front, the default
    // yaw pi/2  on the +X side: the model's left
    // pitch > 0 the eye is above the target (towards -Z) and looks down
    const float cp = std::cos(m_pitch);
    const float sp = std::sin(m_pitch);
    const float cy = std::cos(m_yaw);
    const float sy = std::sin(m_yaw);
    x = m_targetX + m_distance * sy * cp;
    y = m_targetY + m_distance * cy * cp;
    z = m_targetZ - m_distance * sp;
}

void MeshCamera::BuildViewMatrix(float* out) const {
    float eyeX, eyeY, eyeZ;
    GetEyePosition(eyeX, eyeY, eyeZ);
    // Up is -Z; past a pole (cos(pitch) < 0) it turns over, so pitch can grow without end.
    const float upZ = (std::cos(m_pitch) >= 0.0f) ? -1.0f : 1.0f;
    MatLookAt(out, eyeX, eyeY, eyeZ,
              m_targetX, m_targetY, m_targetZ,
              0.0f, 0.0f, upZ);
}

void MeshCamera::BuildProjectionMatrix(float* out, float aspect) const {
    const float nearPlane = NearPlane();
    float farPlane = m_distance * 100.0f;
    if (farPlane < 100.0f) farPlane = 100.0f;
    MatPerspective(out, 0.7854f, aspect, nearPlane, farPlane);
}

float MeshCamera::NearPlane() const {
    const float nearPlane = m_distance * 0.01f;
    return nearPlane < 0.01f ? 0.01f : nearPlane;
}

void MeshCamera::BuildVPMatrix(float* out, float aspect) const {
    float view[16], proj[16];
    BuildViewMatrix(view);
    BuildProjectionMatrix(proj, aspect);
    MatMul(out, view, proj);
}

bool MeshCamera::ProjectSegment(const float vp[16], float nearPlane, const float a[3], const float b[3],
                                ImVec2& outA, ImVec2& outB) {
    // Clip space; with this projection w is the distance in front of the eye.
    struct Clip { float x, y, w; };
    const auto transform = [vp](const float p[3]) {
        return Clip{ p[0] * vp[0] + p[1] * vp[4] + p[2] * vp[8]  + vp[12],
                     p[0] * vp[1] + p[1] * vp[5] + p[2] * vp[9]  + vp[13],
                     p[0] * vp[3] + p[1] * vp[7] + p[2] * vp[11] + vp[15] };
    };
    Clip ca = transform(a), cb = transform(b);
    if (!(ca.w >= nearPlane || cb.w >= nearPlane)) return false;

    const auto cut = [nearPlane](Clip& behind, const Clip& front) {
        const float t = (nearPlane - behind.w) / (front.w - behind.w);
        behind = { behind.x + (front.x - behind.x) * t, behind.y + (front.y - behind.y) * t, nearPlane };
    };
    if (ca.w < nearPlane)      cut(ca, cb);
    else if (cb.w < nearPlane) cut(cb, ca);

    outA = ImVec2(ca.x / ca.w, ca.y / ca.w);
    outB = ImVec2(cb.x / cb.w, cb.y / cb.w);
    return true;
}

void MeshCamera::MatIdentity(float* m) {
    std::memset(m, 0, sizeof(float) * 16);
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

void MeshCamera::MatMul(float* out, const float* a, const float* b) {
    float tmp[16];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            tmp[r * 4 + c] =
                a[r * 4 + 0] * b[0 * 4 + c] +
                a[r * 4 + 1] * b[1 * 4 + c] +
                a[r * 4 + 2] * b[2 * 4 + c] +
                a[r * 4 + 3] * b[3 * 4 + c];
        }
    }
    std::memcpy(out, tmp, sizeof(float) * 16);
}

void MeshCamera::MatPerspective(float* out, float fovY, float aspect, float zn, float zf) {
    std::memset(out, 0, sizeof(float) * 16);
    float tanHalf = std::tan(fovY * 0.5f);
    if (tanHalf < 0.0001f) tanHalf = 0.0001f;
    out[0]  = 1.0f / (aspect * tanHalf);
    out[5]  = 1.0f / tanHalf;
    out[10] = zf / (zf - zn);
    out[11] = 1.0f;
    out[14] = -(zn * zf) / (zf - zn);
}

void MeshCamera::MatLookAt(float* out, float eyeX, float eyeY, float eyeZ,
                           float tgtX, float tgtY, float tgtZ,
                           float upX, float upY, float upZ) {
    float fx = tgtX - eyeX;
    float fy = tgtY - eyeY;
    float fz = tgtZ - eyeZ;
    float fLen = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fLen < 0.0001f) fLen = 0.0001f;
    fx /= fLen; fy /= fLen; fz /= fLen;

    float rx = fy * upZ - fz * upY;
    float ry = fz * upX - fx * upZ;
    float rz = fx * upY - fy * upX;
    float rLen = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rLen < 0.0001f) rLen = 0.0001f;
    rx /= rLen; ry /= rLen; rz /= rLen;

    float ux = ry * fz - rz * fy;
    float uy = rz * fx - rx * fz;
    float uz = rx * fy - ry * fx;

    std::memset(out, 0, sizeof(float) * 16);
    out[0]  = rx;   out[1]  = ux;   out[2]  = fx;   out[3]  = 0.0f;
    out[4]  = ry;   out[5]  = uy;   out[6]  = fy;   out[7]  = 0.0f;
    out[8]  = rz;   out[9]  = uz;   out[10] = fz;   out[11] = 0.0f;
    out[12] = -(rx * eyeX + ry * eyeY + rz * eyeZ);
    out[13] = -(ux * eyeX + uy * eyeY + uz * eyeZ);
    out[14] = -(fx * eyeX + fy * eyeY + fz * eyeZ);
    out[15] = 1.0f;
}

void MeshCamera::MatTranspose(float* out, const float* in) {
    float tmp[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            tmp[c * 4 + r] = in[r * 4 + c];
    std::memcpy(out, tmp, sizeof(float) * 16);
}

} // namespace GGPKExp
