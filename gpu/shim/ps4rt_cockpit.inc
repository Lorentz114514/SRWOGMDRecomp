// Native Cockpit menu. Included inside the overlay's private namespace so all
// controls use the existing synchronized ImGui context and live settings atomics.
ImTextureData* menu_logo_texture = nullptr;
ImVec2 menu_logo_size{};

const std::wstring& MenuLanguage() {
    static const std::wstring language = [] {
        wchar_t lang[64]{};
        const auto len = GetEnvironmentVariableW(L"PS4RT_LANGUAGE", lang, 64);
        if (len && len < 64) {
            if (wcscmp(lang, L"10") == 0) return std::wstring(L"繁體中文");
            if (wcscmp(lang, L"11") == 0) return std::wstring(L"简体中文");
            if (wcscmp(lang, L"0") == 0) return std::wstring(L"日本語");
            if (wcscmp(lang, L"9") == 0) return std::wstring(L"한국어");
            if (wcscmp(lang, L"1") == 0) return std::wstring(L"English");
        }
        wchar_t text[64]{};
        const auto length=GetEnvironmentVariableW(L"SO5_UI_LANGUAGE",text,64);
        return length && length<64 ? std::wstring(text) : std::wstring(L"English");
    }();
    return language;
}

const char* Tr(const wchar_t* english, const wchar_t* french) {
    static std::unordered_map<std::wstring,std::string> translations;
    auto [it,inserted]=translations.try_emplace(english);
    if(inserted) {
        const wchar_t* text=MenuLanguage()==L"Français" ? french : ps4rt_localize(MenuLanguage(),english);
        const int size=WideCharToMultiByte(CP_UTF8,0,text,-1,nullptr,0,nullptr,nullptr);
        it->second.resize(size>0 ? size : 1);
        if(size>0) WideCharToMultiByte(CP_UTF8,0,text,-1,it->second.data(),size,nullptr,nullptr);
        it->second.pop_back();
    }
    return it->second.c_str();
}

void CockpitField(const char* label,std::atomic<int>& value,const char* const* choices,const int* values,int count) {
    ImGui::PushID(label);ImGui::TextWrapped("%s",label);
    ImGui::SetNextItemWidth(-FLT_MIN);Choice("##choice",value,choices,values,count);
    ImGui::Spacing();ImGui::PopID();
}

void CockpitSwitch(const char* label,std::atomic<bool>& value) {
    Row(label);
    const ImVec2 start=ImGui::GetCursorScreenPos(),size(54*base_scale,30*base_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,size.y*.5f);
    ImGui::PushStyleColor(ImGuiCol_Button,value?ImVec4(.10f,.48f,.60f,1):ImVec4(.13f,.22f,.28f,1));
    if(ImGui::Button("##switch",size)) Store(value,!value.load(),true);
    ImGui::PopStyleColor();ImGui::PopStyleVar();
    const float radius=size.y*.32f;
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(start.x+(value?size.x-size.y*.5f:size.y*.5f),start.y+size.y*.5f),radius,value?IM_COL32(94,221,250,255):IM_COL32(150,170,183,255));
    ImGui::PopID();
}

void CockpitHudPresets() {
    if(!Ps4RtHud::Active()) return;
    static std::unique_ptr<So5Hud::PresetLibrary> library;
    static std::string selection;
    if(!library) {
        const char* config=std::getenv("PS4RT_CONFIG");
        if(!config||!*config) return;
        const int output=Ps4RtUltrawide::session_output.load();
        const auto size=Ps4RtUltrawide::Content(output);
        const auto aspect=So5Hud::OutputAspect(size.width,size.height);
        library=std::make_unique<So5Hud::PresetLibrary>(std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(config))).parent_path(),aspect);
        library->Refresh();
    }
    const auto snapshot=library->Snapshot();
    ImGui::Spacing();ImGui::Separator();ImGui::Spacing();
    ImGui::TextWrapped("%s",Tr(L"HUD layout",L"Disposition du HUD"));
    ImGui::BeginDisabled(snapshot.busy);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if(ImGui::BeginCombo("##hud-layout",selection.empty()?Tr(L"Select a HUD preset",L"Choisir un preset HUD"):selection.c_str())) {
        for(size_t i=0;i<snapshot.entries.size();++i) {
            const auto& entry=snapshot.entries[i];ImGui::PushID(int(i));
            ImGui::BeginDisabled(!entry.compatible);
            if(ImGui::Selectable(entry.name.c_str(),selection==entry.name)&&entry.compatible){selection=entry.name;library->Apply(i);}
            ImGui::EndDisabled();ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if(ImGui::Button(Tr(L"Refresh presets",L"Actualiser les presets"),ImVec2(-FLT_MIN,0))) library->Refresh();
    if(ImGui::Button(Tr(L"Open HUD presets folder",L"Ouvrir le dossier des presets HUD"),ImVec2(-FLT_MIN,0))) {
        const char* config=std::getenv("PS4RT_CONFIG");
        bool opened=false;
        if(config&&*config) {
            const auto folder=std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(config))).parent_path()/L"hud-presets";
            std::error_code error;std::filesystem::create_directories(folder,error);
            if(!error)opened=reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
        }
        if(!opened)Ps4RtOverlay::ShowNotice(Tr(L"Could not open the HUD presets folder.",L"Impossible d’ouvrir le dossier des presets HUD."));
    }
    ImGui::EndDisabled();
    const wchar_t* status=nullptr;
    switch(snapshot.status) {
    case So5Hud::LibraryStatus::Scanning:status=L"Scanning HUD presets…";break;
    case So5Hud::LibraryStatus::Applying:status=L"Applying HUD layout…";break;
    case So5Hud::LibraryStatus::Queued:status=L"HUD layout queued for the next frame.";break;
    case So5Hud::LibraryStatus::Failed:status=L"HUD layout could not be changed. See Logs and diagnostics.";break;
    default:break;
    }
    if(status) ImGui::TextWrapped("%s",Tr(status,ps4rt_localize(L"Français",status)));
    ImGui::TextWrapped("%s",Tr(L"Place exported JSON presets in the game’s hud-presets folder. Incompatible presets are disabled.",
        L"Placez les presets JSON exportés dans le dossier hud-presets du jeu. Les presets incompatibles sont désactivés."));
}

void CockpitDisplay() {
    auto& s=Ps4RtSettings::Get();
    const bool wide=ImGui::GetContentRegionAvail().x>700*base_scale;
    if(!ImGui::BeginTable("##display-live",wide?2:1,ImGuiTableFlags_SizingStretchSame)) return;
    ImGui::TableSetupColumn("controls",ImGuiTableColumnFlags_WidthStretch,1);
    if(wide) ImGui::TableSetupColumn("preview",ImGuiTableColumnFlags_WidthStretch,1);
    ImGui::TableNextColumn();
    const char* modes[]={Tr(L"Windowed",L"Fenêtré"),Tr(L"Borderless",L"Sans bordure"),Tr(L"Fullscreen",L"Plein écran")};
    CockpitField(Tr(L"Display mode",L"Mode d’affichage"),s.display_mode,modes,nullptr,3);
    const auto supported=Ps4RtUltrawide::SessionModes(s.display_mode==Ps4RtGraphics::Windowed?s.display_window_modes.load():s.display_fullscreen_modes.load());
    const char* aspects[Ps4RtOutput::AspectCount]{}; int aspect_values[Ps4RtOutput::AspectCount]{},aspect_count=0;
    for(int aspect=0;aspect<Ps4RtOutput::AspectCount;++aspect) if(Ps4RtOutput::Filter(supported,aspect)) {
        aspects[aspect_count]=aspect==0?Tr(L"All",L"Tous"):Ps4RtOutput::AspectNames[aspect];
        aspect_values[aspect_count++]=aspect;
    }
    if(aspect_count) CockpitField(Tr(L"Aspect ratio",L"Format d’image"),s.output_aspect,aspects,aspect_values,aspect_count);
    if(!Ps4RtOutput::Filter(supported,s.output_aspect)) s.output_aspect=Ps4RtOutput::All;
    const int selected=Ps4RtOutput::Select(s.output_res,supported,s.output_aspect);
    if(selected>=0 && selected!=s.output_res) {s.output_res=selected; dirty=true;}
    const char* sizes[Ps4RtOutput::Count]{}; int values[Ps4RtOutput::Count]{},count=0;
    for(int index:Ps4RtOutput::Order) if(Ps4RtOutput::Filter(supported,s.output_aspect)&(1ull<<index)) {
        sizes[count]=Ps4RtOutput::Names[index]; values[count++]=index;
    }
    if(count) CockpitField(Tr(L"Output resolution",L"Résolution de sortie"),s.output_res,sizes,values,count);
    else ImGui::TextWrapped("%s",Tr(L"No verified display mode is available.",L"Aucun mode d’affichage vérifié n’est disponible."));
    ImGui::BeginDisabled(s.display_mode!=Ps4RtGraphics::Windowed);
    const char* fits[]={Tr(L"Original",L"Original"),Tr(L"Stretch to window",L"Étirer à la fenêtre")};
    std::atomic<int> stretch{int(s.window_stretch.load())};
    CockpitField(Tr(L"Image fitting",L"Ajustement de l’image"),stretch,fits,nullptr,2);
    s.window_stretch=stretch!=0;
    ImGui::EndDisabled();
    ImGui::TableNextColumn();
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.5f,.75f,.87f,1));
    ImGui::TextWrapped("%s",Tr(L"Proportions preview",L"Aperçu des proportions"));ImGui::PopStyleColor();
    const ImVec2 pos=ImGui::GetCursorScreenPos();
    const auto surface=Ps4RtOutput::Size{Ps4RtOutput::Widths[s.output_res],Ps4RtOutput::Heights[s.output_res]};
    const float width=ImGui::GetContentRegionAvail().x,height=std::min(width*float(surface.height)/surface.width,240*base_scale);
    const float fitted_width=std::min(width,height*float(surface.width)/surface.height);
    const ImVec2 a(pos.x+(width-fitted_width)*.5f,pos.y),b(a.x+fitted_width,a.y+height);
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(a,b,IM_COL32(2,9,16,255),7*base_scale);
    const bool stretch_image=Ps4RtGraphics::StretchWindow(s.display_mode,s.window_stretch);
    const float image_width=stretch_image?fitted_width:std::min(fitted_width,height*16/9);
    const float image_height=stretch_image?height:std::min(height,fitted_width*9/16);
    const ImVec2 image_a(a.x+(fitted_width-image_width)*.5f,a.y+(height-image_height)*.5f),image_b(image_a.x+image_width,image_a.y+image_height);
    if(menu_art_texture) draw->AddImage(menu_art_texture->GetTexRef(),image_a,image_b);
    else draw->AddRectFilledMultiColor(image_a,image_b,IM_COL32(14,40,61,255),IM_COL32(9,27,43,255),IM_COL32(20,99,120,255),IM_COL32(13,59,81,255));
    draw->AddRect(a,b,IM_COL32(47,89,111,255),7*base_scale);
    ImGui::Dummy(ImVec2(width,height));ImGui::Spacing();
    ImGui::TextWrapped("%s",Tr(L"Output resolution",L"Résolution de sortie"));
    ImGui::Text("%d × %d",surface.width,surface.height);
    if(Ps4RtUltrawide::Enabled()) ImGui::TextWrapped("%s",Tr(
        L"Custom 3D aspect: restart to change ratio. Menus and videos retain their proportions.",
        L"Format 3D personnalisé : redémarrez pour changer de ratio. Menus et vidéos conservent leurs proportions."));
    ImGui::EndTable();
}

void CockpitImage() {
    auto& s=Ps4RtSettings::Get();
    if(!BeginRows("##image-live")) return;
    const char* providers[]={Tr(L"Disabled",L"Désactivé"),"AMD FSR 3.1.5","AMD FSR 4 v7 (INT8)","AMD FSR 4.1.2","DLSS"};
    const int values[]={Ps4RtSettings::UpscalerOff,Ps4RtSettings::UpscalerFsr3,Ps4RtSettings::UpscalerFsr4,Ps4RtSettings::UpscalerFsrSdk24,Ps4RtSettings::UpscalerDlss};
    const bool temporal=Ps4RtOutput::TemporalAllowed(s.output_res);
    const bool available[]={true,temporal&&s.fsr3_available,temporal&&s.fsr4_supported,temporal&&s.fsr_sdk24_supported,temporal&&s.dlss_supported};
    std::atomic<int> provider{s.upscaler.load()};
    Row(Tr(L"Upscaling",L"Reconstruction"));
    const char* preview=providers[0];for(int i=0;i<int(std::size(values));++i)if(values[i]==provider)preview=providers[i];
    if(ImGui::BeginCombo("##provider",preview)) {
        for(int i=0;i<int(std::size(values));++i) {
            ImGui::BeginDisabled(!available[i]);
            if(ImGui::Selectable(providers[i],values[i]==provider)&&available[i]){provider=values[i];dirty=true;}
            ImGui::EndDisabled();
            if(!available[i]&&ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s",Tr(L"Unavailable for this GPU, installed components or output mode.",L"Indisponible pour ce GPU, les composants installés ou le mode de sortie."));
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
    if(provider!=s.upscaler) Ps4RtSettings::SetSceneUpscaler(provider,false);
    const bool manual=s.upscaler==Ps4RtSettings::UpscalerOff;
    if(manual) {
        const auto output=Ps4RtUltrawide::Content(s.output_res);
        const auto selected=Ps4RtScene::NativeInput(s.native_render_height,output.width,output.height,Ps4RtUltrawide::Enabled());
        char label[80]{};std::snprintf(label,sizeof(label),"%u × %u",selected.width,selected.height);
        Row(Tr(L"Render resolution",L"Résolution de rendu"));
        if(ImGui::BeginCombo("##native-render",label)) {
            for(int height:Ps4RtScene::NativeHeights) {
                const auto size=Ps4RtScene::NativeInput(height,output.width,output.height,Ps4RtUltrawide::Enabled());
                const bool fits=size.width<=u32(s.raster_max_width.load()) && size.height<=u32(s.raster_max_height.load());
                std::snprintf(label,sizeof(label),"%u × %u",size.width,size.height);
                ImGui::BeginDisabled(!fits);
                if(ImGui::Selectable(label,s.native_render_height==height) && fits){s.native_render_height=height;dirty=true;}
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if(!manual) {
    const auto input_output=Ps4RtUltrawide::Content(s.output_res);
    pending_scene_preset=Ps4RtScene::ForOutput(pending_scene_preset,input_output.width,input_output.height,Ps4RtUltrawide::Enabled());
    const char* presets[]={Tr(L"Original 1080p",L"1080p d’origine"),Tr(L"Native (100%)",L"Natif (100 %)"),Tr(L"Quality",L"Qualité"),
        Tr(L"Balanced",L"Équilibré"),Tr(L"Performance",L"Performances"),Tr(L"Ultra Performance",L"Ultra Performance")};
    const int preset_values[]={-1,0,1,2,3,4};std::atomic<int> requested{pending_scene_preset};
    // The shared size choices select the CURRENT provider's model/mode.
    // Keep its identity visible; NVIDIA hardware alone does not select DLSS.
    const char* preset_title=Tr(L"Quality preset",L"Preset de reconstruction");
    Row(preset_title);
    if(ImGui::BeginCombo("##value",presets[std::clamp(requested.load()+1,0,5)])) {
        for(int i=0;i<6;++i) {
            const auto input=Ps4RtScene::Input(preset_values[i],input_output.width,input_output.height,Ps4RtUltrawide::Enabled());
            const bool fits=input.width<=input_output.width && input.height<=input_output.height;
            ImGui::BeginDisabled(!fits);
            if(ImGui::Selectable(presets[i],requested==preset_values[i]) && fits)
                Store(requested,preset_values[i],true);
            ImGui::EndDisabled();
            if(!fits && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s",Tr(L"Requires an output resolution of at least 1080p.",L"Nécessite une résolution de sortie d’au moins 1080p."));
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
    pending_scene_preset=requested;
    }
    char dimensions[64]{};
    std::snprintf(dimensions,sizeof(dimensions),"%d × %d",s.active_render_width.load(),s.active_render_height.load());
    InfoRow(Tr(L"Applied render resolution",L"Résolution de rendu appliquée"),dimensions);
    const auto content=Ps4RtUltrawide::Content(s.output_res);
    const auto wanted=Ps4RtScene::RequestedInput(!manual,pending_scene_preset,s.native_render_height,content.width,content.height,Ps4RtUltrawide::Enabled());
    std::snprintf(dimensions,sizeof(dimensions),"%u × %u",wanted.width,wanted.height);
    if(wanted.width!=unsigned(s.active_render_width.load())||wanted.height!=unsigned(s.active_render_height.load()))
        InfoRow(Tr(L"Requested input resolution",L"Résolution de rendu demandée"),dimensions);
    const char* anisotropy_labels[]={Tr(L"Game setting",L"Réglage du jeu"),"×2","×4","×8","×16"};
    ChoiceRow(Tr(L"Anisotropic filtering",L"Filtrage anisotrope"),s.anisotropy,anisotropy_labels,
              Ps4RtGraphics::Anisotropies.data(),int(Ps4RtGraphics::Anisotropies.size()),
              Tr(L"Sharpens textures viewed at an angle. Changes apply after restarting the game.",L"Améliore les textures vues en biais. Les changements s’appliquent après redémarrage du jeu."));
    char active_anisotropy[24]{};
    if(s.startup_anisotropy) std::snprintf(active_anisotropy,sizeof(active_anisotropy),"×%d",s.startup_anisotropy);
    else std::snprintf(active_anisotropy,sizeof(active_anisotropy),"%s",Tr(L"Game setting",L"Réglage du jeu"));
    if(s.anisotropy!=s.startup_anisotropy)InfoRow(Tr(L"Filtering for this session",L"Filtrage de cette session"),active_anisotropy);
    CockpitSwitch(Tr(L"Spatial anti-aliasing (FXAA)",L"Anticrénelage spatial (FXAA)"),s.spatial_aa);
    Row(Tr(L"Sharpening",L"Netteté"));
    int strength=s.sharpen?int(s.sharpness*100.0f+0.5f):0;
    if(ImGui::SliderInt("##value",&strength,0,100,"%d%%",ImGuiSliderFlags_AlwaysClamp)) {
        s.sharpness=strength/100.0f; s.sharpen=strength!=0;
        s.rcas=s.upscaler==Ps4RtSettings::UpscalerOff && strength!=0;
        s.rcas_strength=strength; dirty=true;
    }
    ImGui::PopID();
    ImGui::EndTable();
    ImGui::Spacing();
    if(s.spatial_aa)ImGui::TextWrapped("%s",Tr(L"Optional SDR edge smoothing, including the HUD. May soften fine details.",
        L"Lissage optionnel des contours en SDR, HUD compris. Peut adoucir les détails fins."));
    const auto requested_input=wanted;
    const double x=double(requested_input.width)/content.width,y=double(requested_input.height)/content.height;
    if(!manual)ImGui::TextWrapped("%s: %.1f%% × %.1f%% · %.1f%%",Tr(L"Input scale / pixel count",L"Échelle de rendu / nombre de pixels"),x*100,y*100,x*y*100);
    if(manual) ImGui::TextWrapped("%s",Tr(
        L"Without reconstruction, choose the internal resolution manually. The UI keeps the output resolution. With FSR or DLSS, quality presets control the internal resolution.",
        L"Sans reconstruction, choisissez manuellement la résolution interne. L’UI conserve la résolution de sortie. Avec FSR ou DLSS, les presets gèrent la résolution interne."));
    else switch(pending_scene_preset) {
    case -1:ImGui::TextWrapped("%s",Tr(L"Fixed original 1080p input. Its reconstruction ratio depends on the output resolution.",L"Rendu d’origine fixe en 1080p. Son taux de reconstruction dépend de la résolution de sortie."));break;
    case 0:ImGui::TextWrapped("%s",Tr(L"Input matches output. Temporal anti-aliasing is active without reducing render resolution. Highest GPU workload among these presets.",L"Le rendu correspond à la sortie. L’anticrénelage temporel est actif sans réduire la résolution de rendu. C’est le preset le plus exigeant pour le GPU."));break;
    case 1:ImGui::TextWrapped("%s",Tr(L"Prioritizes fine detail with a moderate reduction in GPU workload.",L"Privilégie les détails fins avec une réduction modérée de la charge GPU."));break;
    case 2:ImGui::TextWrapped("%s",Tr(L"Balances input detail and GPU workload.",L"Équilibre les détails du rendu et la charge GPU."));break;
    case 3:ImGui::TextWrapped("%s",Tr(L"Prioritizes lower GPU workload, with more reconstruction and less fine detail.",L"Privilégie une charge GPU réduite, avec davantage de reconstruction et moins de détails fins."));break;
    case 4:ImGui::TextWrapped("%s",Tr(L"Lowest input resolution and GPU workload. Detail loss and reconstruction artifacts are more likely.",L"Résolution de rendu et charge GPU minimales. Les pertes de détails et les artefacts de reconstruction sont plus probables."));break;
    }
    ImGui::Spacing();
    if(!manual&&pending_scene_preset!=s.scene_preset_applied)ImGui::TextWrapped("%s",Tr(L"The preset is applied when this menu closes.",L"Le preset s’applique à la fermeture de ce menu."));
    if(std::getenv("SRWOGMD_DATA_DIR") && !manual) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.80f, 0.35f, 1.0f));
        ImGui::TextWrapped("%s", (MenuLanguage()==L"简体中文" || MenuLanguage()==L"繁體中文")
            ? "提示：FSR / DLSS 时域超分仅适用于特定 3D 运动矢量管线，在《机战 OG 月之民》中不会激活；建议使用「关闭」并调整渲染分辨率、各向异性过滤、FXAA 与锐化（关闭菜单后自动保存）。"
            : (MenuLanguage()==L"한국어")
            ? "참고: FSR / DLSS 업스케일링은 본 게임 엔진에서 활성화되지 않습니다. '비활성화' 상태에서 렌더링 해상도, 이방성 필터링, FXAA 및 선명도 옵션을 사용하세요."
            : "Note: Temporal upscaling (FSR / DLSS) is inactive in SRW OG MD. Leave Upscaling Disabled and use Render Resolution, Anisotropic Filtering, FXAA, and Sharpening instead.");
        ImGui::PopStyleColor();
    }
    if(s.anisotropy!=s.startup_anisotropy)ImGui::TextWrapped("%s",Tr(L"Anisotropic filtering change saved for the next game launch.",L"Le changement de filtrage anisotrope est enregistré pour le prochain lancement."));
}


const char* CheatText(const wchar_t* english){return Tr(english,ps4rt_localize(L"Français",english));}
bool CheatSwitch(bool on) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,15*base_scale);
    ImGui::PushStyleColor(ImGuiCol_Button,on?ImVec4(.1f,.48f,.60f,1):ImVec4(.13f,.22f,.28f,1));
    const ImVec2 start=ImGui::GetCursorScreenPos(),size(54*base_scale,30*base_scale);
    const bool clicked=ImGui::Button("##switch",size);
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(start.x+(on?39:15)*base_scale,start.y+15*base_scale),9*base_scale,IM_COL32(94,221,250,255));
    ImGui::PopStyleColor();ImGui::PopStyleVar();return clicked;
}
bool CheatValueSelector(int& choice,int count,float width,const char* value) {
    ImGui::TextUnformatted(value);
    const float available=ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(std::max(1.f,std::min(width,available-6*base_scale)));
    // Float slider keeps a small thumb; a two-value integer slider fills half the track.
    float position=float(choice)/float(count-1);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(6*base_scale,2*base_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize,10*base_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,4*base_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding,3*base_scale);
    const int previous=choice;
    if(ImGui::SliderFloat("##value",&position,0.f,1.f,"",ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoInput))
        choice=std::clamp(int(std::lround(position*float(count-1))),0,count-1);
    if(ImGui::IsItemFocused()) {
        const bool right=ImGui::IsKeyPressed(ImGuiKey_RightArrow,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight,true);
        const bool left=ImGui::IsKeyPressed(ImGuiKey_LeftArrow,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft,true);
        if(right!=left)choice=std::clamp(previous+(right?1:-1),0,count-1);
    }
    ImGui::PopStyleVar(4);return choice!=previous;
}
bool CheatMovementSwitch(int& position,float width) {
    const int previous=position;
    const bool comma=MenuLanguage()!=L"English"&&MenuLanguage()!=L"简体中文"&&MenuLanguage()!=L"繁體中文"&&MenuLanguage()!=L"한국어"&&MenuLanguage()!=L"日本語";
    const char* labels[]={"×1",comma?"×1,5":"×1.5","×2"};
    const float available=std::max(3.f,std::min(width,ImGui::GetContentRegionAvail().x-6*base_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(3*base_scale,2*base_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,5*base_scale);
    ImGui::BeginGroup();
    for(int tick=0;tick<3;++tick) {
        if(tick)ImGui::SameLine();ImGui::PushID(tick);
        const bool selected=position==tick;
        ImGui::PushStyleColor(ImGuiCol_Button,selected?ImVec4(.30f,.79f,.94f,1):ImVec4(.08f,.17f,.23f,1));
        ImGui::PushStyleColor(ImGuiCol_Text,selected?ImVec4(.02f,.08f,.12f,1):ImVec4(.86f,.94f,.98f,1));
        if(ImGui::Button(labels[tick],ImVec2(available/3,30*base_scale)))position=tick;
        if(ImGui::IsItemFocused()) {
            const bool right=ImGui::IsKeyPressed(ImGuiKey_RightArrow,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight,true);
            const bool left=ImGui::IsKeyPressed(ImGuiKey_LeftArrow,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft,true)||ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft,true);
            if(right!=left)position=std::clamp(previous+(right?1:-1),0,2);
        }
        ImGui::PopStyleColor(2);ImGui::PopID();
    }
    ImGui::EndGroup();ImGui::PopStyleVar(3);return position!=previous;
}
void CockpitCheats() {
    if (std::getenv("SRWOGMD_DATA_DIR")) {
        auto to_utf8 = [](const wchar_t* text) -> std::string {
            const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
            std::string out(size > 0 ? size : 1, '\0');
            if (size > 0) WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
            if (!out.empty() && out.back() == '\0') out.pop_back();
            return out;
        };
        const auto& lang = MenuLanguage();
        enum LangIdx { LI_ZHT, LI_ZHS, LI_JA, LI_KO, LI_EN };
        LangIdx li = LI_EN;
        if (lang == L"繁體中文") li = LI_ZHT;
        else if (lang == L"简体中文") li = LI_ZHS;
        else if (lang == L"日本語") li = LI_JA;
        else if (lang == L"한국어") li = LI_KO;

        struct CheatUiText {
            const wchar_t* title[5];
            const wchar_t* detail[5];
        };
        static const CheatUiText kCheats[7] = {
            {{L"能力界面獲得經驗（每級+1000）", L"能力界面获得经验（每级+1000）", L"能力画面で経験値獲得（+1000）", L"능력 화면 경험치 획득 (+1000)", L"Ability Screen EXP (+1000)"},
             {L"查看機師能力時自動增加 1000 經驗值並提升等級。", L"查看机师能力时自动增加 1000 经验值并提升等级。", L"パイロット能力表示時にEXPを+1000加算します。", L"파일럿 능력 확인 시 EXP +1000을 추가합니다.", L"Grants +1000 EXP when opening the pilot ability screen."}},
            {{L"我方 HP 不減（無限 HP）", L"我方 HP 不减（无限 HP）", L"味方HP減らない", L"아군 HP 무한", L"Infinite Allied HP"},
             {L"戰鬥受擊時保持我方機體當前 HP 不被扣減。", L"战斗受击时保持我方机体当前 HP 不被扣减。", L"戦闘でダメージを受けても味方のHPが減少しません。", L"전투 피격 시 아군 기체의 HP가 감소하지 않습니다.", L"Prevents allied units from taking HP damage in battle."}},
            {{L"最大行動點數 AP（99,999,999）", L"最大行动点数 AP（99,999,999）", L"AP最大（99,999,999）", L"최대 AP (99,999,999)", L"Max AP (99,999,999)"},
             {L"強化零件 / 商店與整備畫面 AP 自動鎖定為 99,999,999。", L"强化零件 / 商店与整备画面 AP 自动锁定为 99,999,999。", L"APを最大値 99,999,999 に設定します。", L"AP를 최대치 99,999,999로 설정합니다.", L"Sets Action Points (AP) to 99,999,999."}},
            {{L"最大資金（99,999,999）", L"最大资金（99,999,999）", L"資金最大（99,999,999）", L"최대 자금 (99,999,999)", L"Max Funds (99,999,999)"},
             {L"資金自動鎖定為 99,999,999（整備 / 改造可自由消費）。", L"资金自动锁定为 99,999,999（整备 / 改造可自由消费）。", L"所持金を最大値 99,999,999 に設定します。", L"소지 자금을 최대치 99,999,999로 설정합니다.", L"Sets money/credits to 99,999,999."}},
            {{L"最大機師養成點數 PP（9,999）", L"最大机师养成点数 PP（9,999）", L"PP最大（9,999）", L"최대 PP (9,999)", L"Max Pilot PP (9,999)"},
             {L"查看機師能力畫面時將該機師 PP 設為 9,999。", L"查看机师能力画面时将该机师 PP 设为 9,999。", L"パイロット能力表示時にPPを9,999に設定します。", L"파일럿 능력 확인 시 PP를 9,999로 설정합니다.", L"Sets pilot PP to 9,999 on the ability screen."}},
            {{L"敵我雙方不死（最低保留 100 HP）", L"敌我双方不死（最低保留 100 HP）", L"敵味方HP最低100残り", L"피아 모두 불사 (최소 HP 100)", L"Both Sides Undying (Min 100 HP)"},
             {L"敵我任何機體受擊後至少保留 100 HP，方便反覆刷級與養成。", L"敌我任何机体受击后至少保留 100 HP，方便反复刷级与养成。", L"敵味方ともにHPが100未満にならないようにします。", L"적과 아군 모두 HP가 100 미만으로 내려가지 않습니다.", L"Clamps post-damage HP to at least 100 for both allies and enemies."}},
            {{L"我方 EN 不減（無限 EN）", L"我方 EN 不减（无限 EN）", L"味方EN減らない", L"아군 EN 무한", L"Infinite Allied EN"},
             {L"我方機體使用武器或行動時不消耗 EN（補給恢復仍正常生效）。", L"我方机体使用武器或行动时不消耗 EN（补给恢复仍正常生效）。", L"味方機体のEN消費を防ぎます（回復は通常通り適用）。", L"아군 기체의 EN이 감소하지 않습니다 (보급 회복은 정상 적용).", L"Prevents allied units from losing EN when firing weapons or moving."}}
        };
        const wchar_t* intro[5] = {
            L"預設關閉所有作弊項以保持原汁原味，切換立即生效。金手指原作者致謝：allyzc",
            L"默认关闭所有作弊项以保持原汁原味，切换立即生效。金手指原作者致谢：allyzc",
            L"デフォルトでは全てOFFです。切り替えは即座に反映されます。(作成: allyzc)",
            L"기본적으로 모든 치트가 꺼져 있으며 즉시 적용됩니다. (제작: allyzc)",
            L"All cheats start OFF each session. Toggles apply immediately. Credits: allyzc"
        };
        const wchar_t* locked_msg[5] = {
            L"啟動器總開關目前停用作弊功能。若要使用，請在 RecompLauncher 設定中將 Cheats / 修改器總開關設為開啟。",
            L"启动器总开关当前停用作弊功能。若要使用，请在 RecompLauncher 设置中将 Cheats 总开关设为开启。",
            L"ランチャー設定でチート総スイッチが無効です。使用するには設定画面で有効にしてください。",
            L"런처 설정에서 치트 마스터 스위치가 꺼져 있습니다. 사용하려면 런처 설정에서 켜십시오.",
            L"Cheats are locked by the launcher setting (Cheats/Enabled = false). Enable it in RecompLauncher settings to toggle."
        };
        const wchar_t* unavail_msg[5] = {
            L"當前遊戲執行檔未能匹配內建金手指特徵碼。",
            L"当前游戏执行档未能匹配内置金手指特征码。",
            L"この実行ファイルでは内蔵チートのパターンが一致しませんでした。",
            L"현재 실행 파일에서 내장 치트 패턴을 찾을 수 없습니다.",
            L"Built-in cheats unavailable: AOB patterns did not match this executable."
        };
        const wchar_t* hdr[5] = {L"內建修改器 (F1)", L"内置修改器 (F1)", L"内蔵チート (F1)", L"내장 치트 (F1)", L"Built-in Cheats (F1)"};
        const wchar_t* lbl_on[5] = {L"已開啟", L"已开启", L"ON", L"켜짐", L"Enabled"};
        const wchar_t* lbl_off[5] = {L"已關閉", L"已关闭", L"OFF", L"꺼짐", L"Disabled"};

        ImGui::TextWrapped("%s", to_utf8(intro[li]).c_str());
        ImGui::SeparatorText(to_utf8(hdr[li]).c_str());
        const bool avail = srwogmd_cheat_available() != 0;
        const bool master = srwogmd_cheat_master_enabled() != 0;
        if (!master) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.98f, .75f, .42f, 1));
            ImGui::TextWrapped("%s", to_utf8(locked_msg[li]).c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();
        }
        if (!avail) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.98f, .52f, .48f, 1));
            ImGui::TextWrapped("%s", to_utf8(unavail_msg[li]).c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();
        }
        const int n = srwogmd_cheat_count();
        for (int i = 0; i < n; ++i) {
            ImGui::PushID(i);
            const int st = srwogmd_cheat_get(i);
            const float width = ImGui::GetContentRegionAvail().x;
            const float control = std::min(width * .28f, 148 * base_scale);
            const float gap = 18 * base_scale;
            const ImVec2 start = ImGui::GetCursorPos();
            ImGui::BeginGroup();
            ImGui::PushTextWrapPos(start.x + width - control - gap);
            ImGui::TextWrapped("%s", to_utf8(kCheats[i].title[li]).c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.67f, .79f, .85f, 1));
            ImGui::TextWrapped("%s", to_utf8(kCheats[i].detail[li]).c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            ImGui::SameLine(start.x + width - control);
            ImGui::BeginGroup();
            ImGui::BeginDisabled(!avail || !master || st < 0);
            const bool active = st > 0;
            if (CheatSwitch(active)) {
                if (srwogmd_cheat_set(i, active ? 0 : 1)) {
                    Ps4RtOverlay::ShowNotice("Cheat patch refused.");
                }
            }
            ImGui::TextWrapped("%s", to_utf8((active ? lbl_on : lbl_off)[li]).c_str());
            ImGui::EndDisabled();
            ImGui::EndGroup();
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::PopID();
        }
        return;
    }
    static std::array<int,64> pending_choices{};
    ImGui::TextWrapped("%s",CheatText(L"Cheats start off each session. Changes apply immediately."));
    const int count=runtime_cheat_count();
    {
        const bool builtin=true;
        ImGui::PushID(int(builtin));
        ImGui::SeparatorText(CheatText(L"Built-in cheats"));
        bool any=false;
        for(int i=0;i<count;++i)if(bool(runtime_cheat_builtin(i))==builtin) {
            any=true;ImGui::PushID(i);
            const auto* definition=builtin?So5Cheats::Catalog(runtime_cheat_catalog_id(i)):nullptr;
            const int state=runtime_cheat_state(i),choices=runtime_cheat_choice_count(i);
            int selected=runtime_cheat_choice(i);if(selected>=0&&i<64)pending_choices[size_t(i)]=selected;
            const float width=ImGui::GetContentRegionAvail().x,control=std::min(width*.30f,148*base_scale),gap=18*base_scale;
            const ImVec2 start=ImGui::GetCursorPos();
            ImGui::BeginGroup();ImGui::PushTextWrapPos(start.x+width-control-gap);
            ImGui::TextWrapped("%s",definition?CheatText(definition->title):runtime_cheat_name(i));
            ImGui::PushStyleColor(ImGuiCol_Text,definition&&definition->id==8?ImVec4(.98f,.75f,.42f,1):ImVec4(.67f,.79f,.85f,1));
            const char* description=definition?CheatText(definition->detail):runtime_cheat_description(i);
            ImGui::TextWrapped("%s",description&&description[0]?description:CheatText(L"No description supplied by the profile."));
            if(definition&&definition->warning)ImGui::TextWrapped("%s",CheatText(definition->warning));
            ImGui::PopStyleColor();
            if(state<0)ImGui::TextWrapped("%s",CheatText(L"Unavailable for this executable"));
            ImGui::PopTextWrapPos();ImGui::EndGroup();
            ImGui::SameLine(start.x+width-control);ImGui::BeginGroup();ImGui::BeginDisabled(state<0);
            char result[512]{};
            if(runtime_cheat_is_action(i)) {
                if(ImGui::Button(Tr(L"Add",L"Ajouter"))&&runtime_cheat_add(i,result,sizeof(result)))Ps4RtOverlay::ShowNotice(CheatText(L"Code change refused. See Logs and diagnostics."));
            } else if(definition&&definition->id==9&&choices==2) {
                int position=state>0?std::clamp(selected+1,1,2):0;
                if(CheatMovementSwitch(position,control)) {
                    const int code=position==0?runtime_cheat_set(i,0,result,sizeof(result)):runtime_cheat_select(i,position-1,result,sizeof(result));
                    if(code)Ps4RtOverlay::ShowNotice(CheatText(L"Code change refused. See Logs and diagnostics."));
                }
                ImGui::TextWrapped("%s",CheatText(position?L"Enabled":L"Disabled"));
            } else {
                if(CheatSwitch(state>0)) {
                    const int code=state>0?runtime_cheat_set(i,0,result,sizeof(result)):choices&&i<64?runtime_cheat_select(i,pending_choices[size_t(i)],result,sizeof(result)):runtime_cheat_set(i,1,result,sizeof(result));
                    if(code)Ps4RtOverlay::ShowNotice(CheatText(L"Code change refused. See Logs and diagnostics."));
                }
                ImGui::TextWrapped("%s",CheatText(state>0?L"Enabled":L"Disabled"));
                if(choices>1&&i<64) {
                    int choice=std::clamp(pending_choices[size_t(i)],0,choices-1);char label[32];
                    std::snprintf(label,sizeof(label),definition&&definition->id==9?"×%.2g":"%.2g",runtime_cheat_choice_value(i,choice));
                    if(MenuLanguage()!=L"English"&&MenuLanguage()!=L"简体中文"&&MenuLanguage()!=L"繁體中文"&&MenuLanguage()!=L"한국어"&&MenuLanguage()!=L"日本語")for(char* at=label;*at;++at)if(*at=='.')*at=',';
                    if(CheatValueSelector(choice,choices,control,label)) {
                        pending_choices[size_t(i)]=choice;
                        if(state>0&&runtime_cheat_select(i,choice,result,sizeof(result)))Ps4RtOverlay::ShowNotice(CheatText(L"Code change refused. See Logs and diagnostics."));
                    }
                }
            }
            ImGui::EndDisabled();ImGui::EndGroup();ImGui::Spacing();ImGui::Separator();ImGui::PopID();
        }
        if(!any)ImGui::TextWrapped("%s",CheatText(L"No compatible built-in cheats."));
        ImGui::PopID();
    }
    ImGui::TextWrapped("%s",CheatText(L"Disabling a code stops its effect. Items, levels and stats already obtained are kept."));
    if(runtime_cheat_file_problem_count())ImGui::TextWrapped("%s",CheatText(L"Code change refused. See Logs and diagnostics."));
}

void CenteredMenuText(const char* text) {
    const float left=ImGui::GetCursorPosX(),width=ImGui::GetContentRegionAvail().x;
    const char* end=text+std::strlen(text);
    while(text<end) {
        const char* next=ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize(),text,end,width);
        if(next<=text) next=end;
        ImGui::SetCursorPosX(left+std::max(0.0f,(width-ImGui::CalcTextSize(text,next).x)*.5f));
        ImGui::TextUnformatted(text,next);
        text=next;while(text<end && (*text==' ' || *text=='\n' || *text=='\r')) ++text;
    }
    ImGui::SetCursorPosX(left);
}

void ExitConfirmation(const ImGuiViewport* viewport) {
    if(cockpit_exit_confirmation && !ImGui::IsPopupOpen("##so5-exit")) ImGui::OpenPopup("##so5-exit");
    const float desired=560*base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x+viewport->WorkSize.x*.5f,viewport->WorkPos.y+viewport->WorkSize.y*.5f),ImGuiCond_Always,ImVec2(.5f,.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(desired,viewport->WorkSize.x*.88f),0),ImGuiCond_Always);
    if(!ImGui::BeginPopupModal("##so5-exit",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoMove)) return;
    if(!cockpit_exit_confirmation) {ImGui::CloseCurrentPopup();ImGui::EndPopup();return;}
    ImGui::Spacing();CenteredMenuText(Tr(L"Do you want to exit the game?",L"Voulez-vous quitter le jeu ?"));
    ImGui::Spacing();ImGui::Separator();ImGui::Spacing();
    CenteredMenuText(Tr(L"Unsaved game progress will be lost.",L"La progression non sauvegardée sera perdue."));
    ImGui::Dummy(ImVec2(0,12*base_scale));
    const char* cancel=Tr(L"Cancel",L"Annuler"),*exit=Tr(L"Exit to desktop",L"Quitter vers le bureau");
    const float width=ImGui::GetContentRegionAvail().x,gap=ImGui::GetStyle().ItemSpacing.x;
    const float wanted=std::max(ImGui::CalcTextSize(cancel).x,ImGui::CalcTextSize(exit).x)+36*base_scale;
    const bool stacked=wanted*2+gap>width;
    const float button_width=stacked?width:(width-gap)*.5f;
    if(ImGui::Button(cancel,ImVec2(button_width,42*base_scale)) || ImGui::IsKeyPressed(ImGuiKey_Escape,false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false)) {
        cockpit_exit_confirmation=false;ImGui::CloseCurrentPopup();
    }
    ImGui::SetItemDefaultFocus();if(!stacked) ImGui::SameLine();
    if(ImGui::Button(exit,ImVec2(button_width,42*base_scale))) {
        CommitPendingPreset();Ps4RtSettings::Save();dirty=false;
        SDL_Event quit{};quit.type=SDL_EVENT_QUIT;
        if(SDL_PushEvent(&quit)) {cockpit_exit_confirmation=false;ImGui::CloseCurrentPopup();}
    }
    ImGui::EndPopup();
}

void CockpitSmoothness() {
    auto& s=Ps4RtSettings::Get();
    if(BeginRows("##smooth-live")) {
        CockpitSwitch(Tr(L"Vertical synchronization",L"Synchronisation verticale"),s.vsync);
        const char* fps[]={"30 FPS","60 FPS",Tr(L"Unlimited",L"Illimité")}; const int limits[]={30,60,0};
        ChoiceRow(Tr(L"Frame-rate limit",L"Limite d’IPS"),s.fps_limit,fps,limits,3);
        CockpitSwitch(Tr(L"Asynchronous shaders",L"Shaders asynchrones"),s.async_shaders);
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s",s.async_shaders?Tr(L"Smoother gameplay with fewer shader compilation stutters. Brief visual flicker may occasionally appear.",L"Moins de saccades lors de la compilation des shaders. De brefs clignotements visuels peuvent apparaître."):
        Tr(L"First-use shader compilation may briefly interrupt gameplay.",L"La première compilation d’un shader peut brièvement interrompre la fluidité du jeu."));
}

void CockpitController() {
    auto& s = Ps4RtSettings::Get();
    const bool is_zh = (MenuLanguage()==L"简体中文" || MenuLanguage()==L"繁體中文");
    const bool is_ko = (MenuLanguage()==L"한국어");
    if(BeginRows("##pad-live")) {
        SliderRow(Tr(L"Vibration strength",L"Intensité des vibrations"),s.vibration,0,100,"%d%%",nullptr);
        SliderRow(is_zh ? "全局主音量（增益）" : is_ko ? "마스터 볼륨 (증폭)" : "Master volume (boost)",
                  s.master_volume, 0, 200, "%d%%", nullptr);
        CockpitSwitch(is_zh ? "对调手柄确认/取消键 (○ ↔ ×)" : is_ko ? "패드 결정/취소 버튼 교체 (○ ↔ ×)" : "Swap gamepad Confirm / Cancel (○ ↔ ×)",
                      s.swap_confirm);
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s",Tr(L"Controller selection and bindings are available in the launcher.",L"La sélection des périphériques et le mappage sont disponibles dans le lanceur."));
}

void TweakDescription(const wchar_t* text) {
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.67f,.79f,.85f,1));
    ImGui::TextWrapped("%s",Tr(text,ps4rt_localize(L"Français",text)));
    ImGui::PopStyleColor();ImGui::Spacing();
}
void CockpitTweaks() {
    auto& s=Ps4RtSettings::Get();
    ImGui::TextColored(ImVec4(.3f,.85f,1,1),"%s",Tr(L"Tweaks",L"Ajustements"));
    ImGui::Spacing();
    ImGui::SeparatorText((std::string(Tr(L"Change leader",L"Changer de leader"))+" (Let Me Lead! Fidel!)").c_str());
    TweakDescription(L"During exploration, use D-pad left/right or O/P to change leader. Your choice is saved.");
    auto& enabled=Ps4RtSettings::Get().exploration_leader_enabled;
    ImGui::BeginDisabled(!Ps4RtLeader::Available());
    ImGui::PushID("leader-tweak");
    const float width=ImGui::GetContentRegionAvail().x;
    const ImVec2 start=ImGui::GetCursorPos();
    ImGui::BeginGroup();ImGui::PushTextWrapPos(start.x+width-88*base_scale);
    ImGui::TextWrapped("%s",Tr(L"Change leader during exploration",L"Changer de leader en exploration"));
    ImGui::PopTextWrapPos();ImGui::EndGroup();
    ImGui::SameLine(start.x+width-72*base_scale);
    if(CheatSwitch(enabled.load())) Store(enabled,!enabled.load(),true);
    ImGui::PopID();ImGui::Spacing();
    ImGui::EndDisabled();
    if(Ps4RtLeader::Available()) {
        ImGui::BeginDisabled(!enabled);
        if(enabled)Ps4RtLeader::Inspect();
        const auto leader=Ps4RtLeader::GetView();
        ImGui::Spacing();ImGui::Separator();ImGui::Spacing();
        const char* names[]={"Fidel","Miki","Victor","Fiore","Emmerson","Anne"};
        const char* choices[6]{};int ids[6]{},count=0;
        for(int id=0;id<6;++id)if(leader.available_mask&(1u<<id)) {choices[count]=names[id];ids[count++]=id;}
        if(count) {
            std::atomic<int> selection{leader.current};
            ImGui::BeginDisabled(!leader.ready || leader.result==Ps4RtLeader::Result::Pending);
            CockpitField(Tr(L"Exploration leader",L"Leader en exploration"),selection,choices,ids,count);
            ImGui::EndDisabled();
            if(selection!=leader.current && !Ps4RtLeader::Request(selection))
                Ps4RtOverlay::ShowNotice(Tr(L"Leader change refused. See Logs and diagnostics.",L"Changement de leader refusé. Consultez le journal et le diagnostic."));
        } else {
            ImGui::TextWrapped("%s",Tr(L"Exploration leader unavailable in the current scene.",L"Changement de leader indisponible dans la scène actuelle."));
        }
        ImGui::TextWrapped("%s",Tr(L"During exploration, use D-pad left/right or O/P to change leader. Your choice is saved and restored after loading or battle. Menu choices apply after Resume.",
            L"En exploration, utilisez la croix gauche/droite ou O/P pour changer de leader. Votre choix est mémorisé et restauré après un chargement ou un combat. Un choix dans ce menu s’applique après Reprendre."));
          ImGui::Spacing();
          ImGui::TextWrapped("%s",Tr(L"After changing leader, move clear of a zone entrance before using it. Story transitions remain unchanged.",
              L"Après un changement de leader, éloignez-vous de l’entrée d’une zone avant de la franchir. Les transitions du scénario restent inchangées."));
        if(leader.result==Ps4RtLeader::Result::Pending)
            ImGui::TextWrapped("%s",Tr(L"Resume to apply the selected exploration leader.",L"Reprenez le jeu pour appliquer le leader sélectionné."));
        else if(leader.result==Ps4RtLeader::Result::Applied)
            ImGui::TextWrapped("%s",Tr(L"Leader changed.",L"Leader changé."));
        else if(leader.result==Ps4RtLeader::Result::Refused)
            ImGui::TextWrapped("%s",Tr(L"Leader change refused. See Logs and diagnostics.",L"Changement de leader refusé. Consultez le journal et le diagnostic."));
        ImGui::EndDisabled();
    } else {
        ImGui::TextWrapped("%s",Tr(L"This patch is unavailable for the prepared game version.",L"Ce patch est indisponible pour la version du jeu préparée."));
    }
    ImGui::Spacing();ImGui::SeparatorText(Tr(L"Camera fixes",L"Réglages de la caméra"));
    TweakDescription(L"Softens positional camera follow. Original restores the game setting.");
    ImGui::BeginDisabled(!Ps4RtCameraComfort::Available());
    const char* follow_modes[]={Tr(L"Original",L"Original"),
        Tr(L"Light damping",L"Amortissement léger"),Tr(L"Damped follow",L"Suivi amorti")};
    const int previous=s.camera_follow.load();
    CockpitField(Tr(L"Camera follow",L"Suivi de la caméra"),s.camera_follow,follow_modes,nullptr,3);
    if(previous!=s.camera_follow.load()&&!Ps4RtCameraComfort::Select(s.camera_follow.load()))s.camera_follow=previous;
    ImGui::EndDisabled();
    if(!Ps4RtCameraComfort::Available())TweakDescription(L"This patch is unavailable for the prepared game version.");
    ImGui::Spacing();ImGui::SeparatorText(Tr(L"HUD adjust",L"Disposition du HUD"));
    if(Ps4RtHud::Active())CockpitHudPresets();
    else TweakDescription(L"This patch is unavailable for the prepared game version.");

}

void CockpitPerformance() {
    auto& s=Ps4RtSettings::Get();
    if(BeginRows("##stats-live")) {
        CockpitSwitch(Tr(L"Show in game",L"Afficher en jeu"),s.show_fps);
        ImGui::EndTable();
    }
    ImGui::BeginDisabled(!s.show_fps);
    const bool technical = s.overlay_layout == Ps4RtPerfStats::Technical;
    ImGui::BeginDisabled(technical);
    const char* metrics[]={Tr(L"Frames per second (FPS)",L"Images par seconde (IPS)"),Tr(L"Frame time",L"Temps par image"),
        Tr(L"Active upscaler",L"Reconstruction active"),Tr(L"GPU name and load",L"Nom et charge du GPU"),Tr(L"CPU usage",L"Utilisation du CPU"),
        Tr(L"System memory",L"Mémoire système"),Tr(L"Video memory",L"Mémoire vidéo"),Tr(L"Application version",L"Version de l’application"),Tr(L"Busiest CPU thread",L"Thread CPU le plus chargé")};
    if(ImGui::BeginTable("##metrics",ImGui::GetContentRegionAvail().x>640*base_scale?2:1)) {
        for(unsigned i=0;i<std::size(metrics);++i) {
            ImGui::TableNextColumn(); bool value=technical || (s.overlay_items&(1u<<i))!=0;
            if(ImGui::Checkbox(metrics[i],&value)) {s.overlay_items=value?(s.overlay_items|(1u<<i)):(s.overlay_items&~(1u<<i)); dirty=true;}
        }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    ImGui::Spacing();
    if(BeginRows("##stats-models")) {
        ImGui::BeginDisabled(!technical && !(s.overlay_items & Ps4RtPerfStats::Gpu));
        CockpitSwitch(Tr(L"Show GPU model",L"Afficher le modèle du GPU"),s.overlay_gpu_model);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!technical && !(s.overlay_items & Ps4RtPerfStats::Cpu));
        CockpitSwitch(Tr(L"Show CPU model",L"Afficher le modèle du CPU"),s.overlay_cpu_model);
        ImGui::EndDisabled();
        ImGui::EndTable();
    }
    if(BeginRows("##stats-style")) {
        const char* corners[]={Tr(L"Top left",L"En haut à gauche"),Tr(L"Top right",L"En haut à droite"),Tr(L"Bottom left",L"En bas à gauche"),Tr(L"Bottom right",L"En bas à droite"),Tr(L"Top center",L"En haut au milieu"),Tr(L"Bottom center",L"En bas au milieu")};
        ChoiceRow(Tr(L"Position",L"Position"),s.overlay_corner,corners,nullptr,6);
        const char* layouts[]={Tr(L"One line",L"Une seule ligne"),Tr(L"One item per line",L"Un indicateur par ligne"),Tr(L"Technical",L"Technique")};
        ChoiceRow(Tr(L"Overlay type",L"Type d’affichage"),s.overlay_layout,layouts,nullptr,3);
        SliderRow(Tr(L"Text size",L"Taille du texte"),s.overlay_scale,50,300,"%d%%",nullptr);
        SliderRow(Tr(L"Background opacity",L"Opacité du fond"),s.overlay_opacity,0,100,"%d%%",nullptr);
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
}

void CockpitGuide() {
    struct GuideEntry {
        int cat; // 0=STAGE, 1=ROUTE, 2=SECRET
        std::string key;
        std::string zh;
        std::string en;
        std::string ko;
    };
    static bool loaded = false;
    static std::vector<GuideEntry> entries;
    static std::string loaded_path;
    static int guide_cat = 0; // 0=All, 1=Stages, 2=Routes, 3=Secrets
    static int guide_lang = -1; // 0=ZH, 1=EN, 2=KO
    static char search_buf[128]{};

    if (guide_lang < 0) {
        const auto& ml = MenuLanguage();
        if (ml == L"简体中文" || ml == L"繁體中文") guide_lang = 0;
        else if (ml == L"한국어") guide_lang = 2;
        else guide_lang = 1;
    }

    if (!loaded) {
        loaded = true;
        std::vector<std::filesystem::path> candidates;
        if (const char* env_p = std::getenv("SRWOGMD_GUIDE_TSV"); env_p && *env_p) {
            candidates.emplace_back(std::u8string_view(reinterpret_cast<const char8_t*>(env_p)));
        }
        wchar_t exe_buf[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH)) {
            const auto exe_dir = std::filesystem::path(exe_buf).parent_path();
            candidates.push_back(exe_dir / L"srwogmd_guide.tsv");
            candidates.push_back(exe_dir.parent_path() / L"srwogmd_guide.tsv");
        }
        for (const auto& p : candidates) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(p, ec)) continue;
            std::FILE* f = _wfopen(p.c_str(), L"rb");
            if (!f) continue;
            std::fseek(f, 0, SEEK_END);
            const long sz = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (sz > 0 && sz < 8 * 1024 * 1024) {
                std::string raw(size_t(sz), '\0');
                const size_t n = std::fread(raw.data(), 1, raw.size(), f);
                raw.resize(n);
                // Strip UTF-8 BOM if present
                size_t pos = (raw.size() >= 3 && u8(raw[0]) == 0xEF && u8(raw[1]) == 0xBB && u8(raw[2]) == 0xBF) ? 3 : 0;
                while (pos < raw.size()) {
                    size_t nl = raw.find('\n', pos);
                    if (nl == std::string::npos) nl = raw.size();
                    std::string line = raw.substr(pos, nl - pos);
                    pos = nl + 1;
                    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                    if (line.empty() || line[0] == '#') continue;
                    size_t t1 = line.find('\t');
                    if (t1 == std::string::npos) continue;
                    size_t t2 = line.find('\t', t1 + 1);
                    if (t2 == std::string::npos) continue;
                    size_t t3 = line.find('\t', t2 + 1);
                    if (t3 == std::string::npos) continue;
                    size_t t4 = line.find('\t', t3 + 1);
                    if (t4 == std::string::npos) continue;
                    const std::string cat_s = line.substr(0, t1);
                    GuideEntry e;
                    e.cat = (cat_s == "STAGE") ? 0 : (cat_s == "ROUTE") ? 1 : 2;
                    e.key = line.substr(t1 + 1, t2 - t1 - 1);
                    e.zh  = line.substr(t2 + 1, t3 - t2 - 1);
                    e.en  = line.substr(t3 + 1, t4 - t3 - 1);
                    e.ko  = line.substr(t4 + 1);
                    entries.push_back(std::move(e));
                }
                loaded_path = p.string();
            }
            std::fclose(f);
            if (!entries.empty()) break;
        }
    }

    // Header & language switcher
    const char* cat_labels_zh[] = { "全部", "关卡 SR 点", "路线分歧 & 结局", "隐藏机体 / 武器 / 芯片" };
    const char* cat_labels_en[] = { "All", "Stages & SR", "Routes & Ending", "Secrets" };
    const char* cat_labels_ko[] = { "전체", "스테이지 SR", "루트 분기 & 엔딩", "숨겨진 요소" };
    const char** cat_labels = (guide_lang == 0) ? cat_labels_zh : (guide_lang == 2) ? cat_labels_ko : cat_labels_en;

    for (int c = 0; c < 4; ++c) {
        if (c > 0) ImGui::SameLine();
        const bool sel = (guide_cat == c);
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(.18f, .55f, .72f, 1.0f) : ImVec4(.07f, .16f, .24f, 1.0f));
        ImGui::PushID(100 + c);
        if (ImGui::Button(cat_labels[c])) guide_cat = c;
        ImGui::PopID();
        ImGui::PopStyleColor();
    }

    ImGui::SameLine(0.0f, 18.0f * base_scale);
    const char* lang_btns[] = { "中文", "EN", "한국어" };
    for (int l = 0; l < 3; ++l) {
        if (l > 0) ImGui::SameLine();
        const bool sel = (guide_lang == l);
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(.24f, .64f, .44f, 1.0f) : ImVec4(.07f, .16f, .24f, 1.0f));
        ImGui::PushID(200 + l);
        if (ImGui::Button(lang_btns[l])) guide_lang = l;
        ImGui::PopID();
        ImGui::PopStyleColor();
    }

    if (guide_lang == 2) {
        ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.35f, 1.0f), "%s",
            "※ 한국어 가이드는 자동/커뮤니티 번역으로, 일부 기체명·용어가 게임 내 공식 표기와 다를 수 있습니다.");
    }

    // Search bar
    ImGui::SetNextItemWidth(340.0f * base_scale);
    const char* search_hint = (guide_lang == 0) ? "搜索话数/关键词 (如 34, 拳帝, 月球)..."
                            : (guide_lang == 2) ? "스테이지/키워드 검색 (예: 34, 쿠스트웰)..."
                                                : "Filter stage or keyword (e.g. 34, Moon, Coustwell)...";
    ImGui::InputTextWithHint("##guide-search", search_hint, search_buf, sizeof(search_buf));
    if (search_buf[0]) {
        ImGui::SameLine();
        if (ImGui::Button("×##clear-search")) search_buf[0] = '\0';
    }
    ImGui::Separator();

    if (entries.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.4f, 1.0f),
            "Guide data file (srwogmd_guide.tsv) not found next to SRWOGMDRecomp.exe.");
        return;
    }

    auto to_lower_ascii = [](const std::string& s) {
        std::string r = s;
        for (char& ch : r) if (ch >= 'A' && ch <= 'Z') ch = char(ch + ('a' - 'A'));
        return r;
    };
    const std::string needle = to_lower_ascii(search_buf);

    if (ImGui::BeginChild("##guide-scroll", ImVec2(0, 0), ImGuiChildFlags_None)) {
        int shown = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            if (guide_cat == 1 && e.cat != 0) continue;
            if (guide_cat == 2 && e.cat != 1) continue;
            if (guide_cat == 3 && e.cat != 2) continue;

            const std::string& body = (guide_lang == 0) ? e.zh : (guide_lang == 2) ? e.ko : e.en;
            if (!needle.empty()) {
                if (to_lower_ascii(e.key).find(needle) == std::string::npos &&
                    to_lower_ascii(body).find(needle) == std::string::npos &&
                    to_lower_ascii(e.zh).find(needle) == std::string::npos &&
                    to_lower_ascii(e.en).find(needle) == std::string::npos) {
                    continue;
                }
            }
            const ImVec4 tag_col = (e.cat == 1) ? ImVec4(0.95f, 0.78f, 0.35f, 1.0f)
                                 : (e.cat == 2) ? ImVec4(0.45f, 0.92f, 0.62f, 1.0f)
                                                : ImVec4(0.40f, 0.85f, 1.00f, 1.0f);
            ImGui::TextColored(tag_col, "[%s]", e.key.c_str());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(body.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ++shown;
        }
        if (shown == 0) {
            ImGui::TextDisabled("%s", (guide_lang == 0) ? "未找到匹配的攻略条目。"
                                    : (guide_lang == 2) ? "일치하는 가이드 항목이 없습니다."
                                                        : "No matching guide entries found.");
        }
    }
    ImGui::EndChild();
}

void CockpitMenu() {
    auto& s=Ps4RtSettings::Get();
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x+viewport->WorkSize.x*.5f,viewport->WorkPos.y+viewport->WorkSize.y*.5f),ImGuiCond_Always,ImVec2(.5f,.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(1080.0f*base_scale,viewport->WorkSize.x*.9f),std::min(790.0f*base_scale,viewport->WorkSize.y*.86f)),ImGuiCond_Always);
    if(!ImGui::Begin("##so5-cockpit",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoMove)) {ImGui::End();return;}
    bool keep_open=true;
    if(menu_logo_texture) {
        const float h=90*base_scale,w=h*menu_logo_size.x/menu_logo_size.y;
        ImGui::Image(menu_logo_texture->GetTexRef(),ImVec2(w,h)); ImGui::SameLine(0,24*base_scale);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(.3f,.85f,1,1),"%s",Tr(L"IN-GAME SETTINGS",L"RÉGLAGES EN JEU"));
    ImGui::TextWrapped("%s",Tr(L"Your game, your settings.",L"Votre partie, vos réglages."));
    ImGui::TextDisabled("Windows · %s",PS4RT_VERSION_STRING);
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowWidth()-ImGui::GetStyle().WindowPadding.x-ImGui::GetFrameHeight());
    if(ImGui::Button("×##close",ImVec2(ImGui::GetFrameHeight(),ImGui::GetFrameHeight()))) keep_open=false;
    ImGui::Separator();
    constexpr int order[]={0,1,2,7,3,4,5};
    constexpr int count=std::size(order);
    if(!ImGui::GetIO().WantTextInput && !cockpit_exit_confirmation) {
        const int step=ImGui::IsKeyPressed(ImGuiKey_GamepadR1,false)||ImGui::IsKeyPressed(ImGuiKey_E,false)?1:
            ImGui::IsKeyPressed(ImGuiKey_GamepadL1,false)||ImGui::IsKeyPressed(ImGuiKey_Q,false)?-1:0;
        if(step) {
            const auto found=std::find(std::begin(order),std::end(order),s.menu_tab.load());
            const int at=found==std::end(order)?0:int(found-std::begin(order));
            requested_tab=order[(at+step+count)%count];
        }
    }
    const float footer=ImGui::GetTextLineHeightWithSpacing()*2+ImGui::GetFrameHeightWithSpacing();
    const char* guide_tab_lbl = (MenuLanguage()==L"简体中文" || MenuLanguage()==L"繁體中文" || MenuLanguage()==L"日本語")
        ? "攻略" : (MenuLanguage()==L"한국어" ? "가이드" : "Guide");
    const char* tabs[]={Tr(L"Display",L"Affichage"),Tr(L"Image",L"Image"),Tr(L"Cheats",L"Triches"),Tr(L"Smoothness",L"Fluidité"),Tr(L"Controller",L"Manette"),Tr(L"Performance",L"Performances"),Tr(L"Tweaks",L"Ajustements"),guide_tab_lbl};
    if(requested_tab>=0) {s.menu_tab=std::clamp(requested_tab,0,7);requested_tab=-1;dirty=true;}
    const int columns=ImGui::GetContentRegionAvail().x<850*base_scale?4:count;
    if(ImGui::BeginTable("##cockpit-tabs",columns,ImGuiTableFlags_SizingStretchSame)) {
        for(int tab:order) {
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Button,s.menu_tab==tab?ImVec4(.07f,.22f,.29f,1):ImVec4(.03f,.10f,.15f,1));
            ImGui::PushStyleColor(ImGuiCol_Text,s.menu_tab==tab?ImVec4(.35f,.88f,1,1):ImVec4(.68f,.80f,.87f,1));
            auto label=std::string(tabs[tab]);
            const float text_width=ImGui::CalcTextSize(label.c_str()).x;
            if(text_width>ImGui::GetContentRegionAvail().x-ImGui::GetStyle().FramePadding.x*2) {
                size_t split=0;
                for(size_t at=1;at<label.size();++at) {
                    if((static_cast<unsigned char>(label[at])&0xc0)==0x80) continue;
                    if(ImGui::CalcTextSize(label.c_str(),label.c_str()+at).x>=text_width*.5f) {split=at;break;}
                }
                if(split) label.insert(split,"\n");
            }
            label+="###cockpit-tab";
            ImGui::PushID(tab);
            if(ImGui::Button(label.c_str(),ImVec2(-FLT_MIN,56*base_scale))) {s.menu_tab=tab;dirty=true;}
            ImGui::PopID();ImGui::PopStyleColor(2);
        }
        ImGui::EndTable();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(12*base_scale,10*base_scale));
    ImGui::PushID(s.menu_tab.load());
    if(ImGui::BeginChild("##live-controls",ImVec2(0,-footer))) {
        switch(s.menu_tab.load()) {case 0:CockpitDisplay();break;case 1:CockpitImage();break;case 2:CockpitCheats();break;case 3:CockpitSmoothness();break;case 4:CockpitController();break;case 6:CockpitTweaks();break;case 7:CockpitGuide();break;default:CockpitPerformance();break;}
    }
    ImGui::EndChild();ImGui::PopID();ImGui::PopStyleVar();
    ImGui::Separator();
    ImGui::TextWrapped("%s  |  F1: Cheats  ·  F2: Guide",Tr(L"Tabs: L1 / R1 or Q / E. Insert: close.",L"Onglets : L1 / R1 ou Q / E. Inser : fermer."));
    const float buttons=ImGui::CalcTextSize(Tr(L"Exit game",L"Quitter le jeu")).x+ImGui::CalcTextSize(Tr(L"Resume",L"Reprendre")).x+90*base_scale;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.0f,ImGui::GetContentRegionAvail().x-buttons));
    if(ImGui::Button(Tr(L"Exit game",L"Quitter le jeu"))) {cockpit_exit_confirmation=true;ImGui::OpenPopup("##so5-exit");}
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.24f,.79f,.94f,1));
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.02f,.07f,.12f,1));
    if(ImGui::Button(Tr(L"Resume",L"Reprendre"))) keep_open=false;
    ImGui::PopStyleColor(2);
    const bool confirming=cockpit_exit_confirmation;
    ExitConfirmation(viewport);
    if(ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false)&&!cancel_was_editing&&!confirming) keep_open=false;
    ImGui::End(); if(!keep_open) {cockpit_exit_confirmation=false;SetOpen(false);}
}
