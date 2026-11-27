#include "CRenderer.h"

#include "d3drender.h"

CRenderer::CRenderer() {
    screenFont = new CD3DFont("Tahoma", 10, FCR_BORDER);
    infoFont = new CD3DFont( "Small Fonts", 8, FCR_BORDER );
    // Verdana bold + border: close to the SA-MP player nametag in the reference
    // image. Height 12 keeps the id readable without dwarfing the player model.
    idFont = new CD3DFont( "Verdana", 12, FCR_BOLD | FCR_BORDER );
    renderer = new CD3DRender(128);
    isInit = false;
}

CRenderer::~CRenderer() {
    uninit();
    delete screenFont;
    delete infoFont;
    delete idFont;
    delete renderer;
}

void CRenderer::init(IDirect3DDevice9* dev) {
    screenFont->Initialize(dev);
    infoFont->Initialize(dev);
    idFont->Initialize(dev);
    renderer->Initialize(dev);
    isInit = true;
}

void CRenderer::uninit() {
    screenFont->Invalidate();
    infoFont->Invalidate();
    idFont->Invalidate();
    renderer->Invalidate();
    isInit = false;
}

bool CRenderer::IsInited() {
    return isInit;
}
