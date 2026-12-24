// rl_summary.h: reticulayer_summary.txt (WriteSummary).
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// ---------------------------------------------------------------------------------------------
// Summary
// ---------------------------------------------------------------------------------------------
static void WriteSummary(const char* reason) {
    std::string out;
    char line[2048];
    {
        std::lock_guard<std::mutex> l(g_st);
        snprintf(line, sizeof line,
                 "Reticulayer summary (%s)\nuptime %.1f s, frames presented %llu, draws seen %llu, images created %llu\n"
                 "device: %s\n\n",
                 reason, (GetTickCount() - g_t0) / 1000.0, (unsigned long long)g_frames, (unsigned long long)g_draws,
                 (unsigned long long)g_imagesCreated, g_deviceName.c_str());
        out += line;
        out += MemLine("now") + "\n\n";
        snprintf(line, sizeof line,
                 "filter override: %s, targets: %s\n  draws with a smooth (patched) shader %llu, %u twin pipelines, "
                 "world copies filtered %llu, text draws %llu, portrait draws %llu\n"
                 "  shadow sets made %llu (of them for a refill %llu), failed %llu\n\n",
                 g_ovOn ? "ON" : "OFF", g_targetText.c_str(), (unsigned long long)g_smoothDraws,
                 (unsigned)g_altPipe.size(), (unsigned long long)g_worldDraws, (unsigned long long)g_textDraws,
                 (unsigned long long)g_portDraws,
                 (unsigned long long)g_shadowAllocs, (unsigned long long)g_shadowRefills,
                 (unsigned long long)g_shadowFails);
        out += line;
        if (g_edgeSkip1x) {
            snprintf(line, sizeof line, "edge_skip_1x: world copies left to the game at 1x %llu\n", (unsigned long long)g_edSkip1xDraws);
            out += line;
        }
        if (g_edgeDepth > 0) {
            if (g_edOffSkip) {  // (before the edge depth line: the pass counts go on at its end)
                snprintf(line, sizeof line, "edge_off_skip: world passes not copied while the override was off %llu\n\n",
                         (unsigned long long)g_edOffSkipped);
                out += line;
            }
            snprintf(line, sizeof line,
                     "edge depth: world copies with depth edges %llu, without (no depth copy yet) %llu; depth copies %llu\n\n",
                     (unsigned long long)g_edDraws, (unsigned long long)g_edFallback, (unsigned long long)g_edCopyCount);
            out += line;
            if (g_eaPrepass) {
                out.resize(out.size() - 2);  // on the same line
                snprintf(line, sizeof line, "; products passes %llu, skipped %llu\n\n", (unsigned long long)g_ppPasses,
                         (unsigned long long)g_ppSkipped);
                out += line;
            }
            if (g_creaseFlags) {
                out.resize(out.size() - 2);  // on the same line
                snprintf(line, sizeof line, "; flag passes %llu, skipped (the game's compute state in the command buffer) %llu\n\n",
                         (unsigned long long)g_fgPasses, (unsigned long long)g_fgSkipped);
                out += line;
            }
            if (g_creaseMask) {
                out.resize(out.size() - 2);  // on the same line
                snprintf(line, sizeof line, "; mask passes %llu\n\n", (unsigned long long)g_mkPasses);
                out += line;
            }
            if (g_edDefer) {
                out.resize(out.size() - 2);  // on the same line
                snprintf(line, sizeof line, "; copies recorded late %llu, dropped (the same world pass again) %llu, world copies while a copy waited %llu\n\n",
                         (unsigned long long)g_edDeferred, (unsigned long long)g_edDropped, (unsigned long long)g_edDeferMiss);
                out += line;
                for (auto& kv : g_edFlushWhy) {
                    snprintf(line, sizeof line, "  edge_defer_copy: %llu x %s\n", (unsigned long long)kv.second, kv.first.c_str());
                    out += line;
                }
                if (!g_edFlushWhy.empty()) out += "\n";
            }
        }

        if (g_redraw) {
            size_t live = 0;
            for (auto& kv : g_twins) live += kv.second.size();
            std::string at, seen;
            for (auto& kv : g_twinDrawsAt)
                if (kv.second) at += (at.empty() ? " (" : ", ") + QStr(kv.first) + "x " + std::to_string(kv.second);
            if (!at.empty()) at += ")";
            for (auto& kv : g_textScaleDraws) {
                char sb[48];
                snprintf(sb, sizeof sb, "%s%.2fx %llu", seen.empty() ? "" : ", ", kv.first / 100.0, (unsigned long long)kv.second);
                seen += sb;
            }
            unsigned drawn = 0, stay = 0;
            for (auto& kv : g_icons) (kv.second.job->state == 1 ? drawn : stay) += kv.second.job->state != 0;
            snprintf(line, sizeof line,
                     "text redraw: twins made %llu, live %u, draws through a twin %llu%s; text draws by measured scale: %s; "
                     "magnified without a twin %llu (twin not made yet %llu, no set %llu); "
                     "big-font text draws (atlases outside the font-atlas rule) %llu; images no font matched %llu (%llu ms); picture draws through a twin %llu, through the filter instead %llu; catalog icons drawn %u, left as they are %u; round menu boxes drawn %llu, left as they are %llu\n\n",
                     (unsigned long long)g_twinsMade, (unsigned)live, (unsigned long long)g_twinDraws, at.c_str(),
                     seen.empty() ? "none" : seen.c_str(),
                     (unsigned long long)(g_textNoTwinWait + g_textNoTwinSet), (unsigned long long)g_textNoTwinWait, (unsigned long long)g_textNoTwinSet,
                     (unsigned long long)g_bigFontDraws, (unsigned long long)g_noFontN, (unsigned long long)g_noFontMs,
                     (unsigned long long)g_picDraws, (unsigned long long)g_picFiltered, drawn, stay, (unsigned long long)g_boxDraws,
                     (unsigned long long)g_boxLeft);
            out += line;
        }
        if (g_panelScale) {
            snprintf(line, sizeof line,
                     "panel scale: twins made %llu (live: %u framebuffers, %u images), passes into twins %llu, reads of twins %llu "
                     "(%llu not at the twin's scale, %llu left on the game image), barriers mirrored %llu, twins read by other "
                     "shaders than #15 %llu, draws with a fixed viewport in twin passes %llu, twins that failed %llu, "
                     "framebuffers left at 1x %llu, twins dropped %llu, transfers on panels with a twin %llu, clears repeated on twins "
                     "(colour %llu, depth %llu); all twins made "
                     "again at a newly measured UI scale %llu times (now at %s); twins freed with their destroyed panels %llu; "
                     "read-backs of panels with the twin scaled into them first %llu; "
                     "shared depth twins made %llu (live %u, given to %llu panels; passes that loaded one another panel had "
                     "drawn into, uncleared %llu; depths read by a shader %llu)\n\n",
                     (unsigned long long)g_rtMade, (unsigned)g_rtFbs.size(), (unsigned)g_rtImgs.size(),
                     (unsigned long long)g_rtPasses, (unsigned long long)g_rtReads, (unsigned long long)g_rtReadsOff,
                     (unsigned long long)g_rtMissed, (unsigned long long)g_rtBarriers, (unsigned long long)g_rtForeign,
                     (unsigned long long)g_rtStaticVp, (unsigned long long)g_rtFailed, (unsigned long long)g_rtRefused,
                     (unsigned long long)g_rtBadN, (unsigned long long)g_rtTransfers, (unsigned long long)g_rtColClears,
                     (unsigned long long)g_rtDepthClears, (unsigned long long)g_rtRescales,
                     g_rtCurQ ? (QStr(g_rtCurQ) + "x").c_str() : "none", (unsigned long long)g_rtFreed,
                     (unsigned long long)g_rtReadBacks, (unsigned long long)g_rtDepthMade, (unsigned)g_rtDepth.size(),
                     (unsigned long long)g_rtDepthShared, (unsigned long long)g_rtDepthNoClear, (unsigned long long)g_rtDepthReads);
            out += line;
        }
        out += "== Swapchains\n";
        for (auto& kv : g_swapchains) {
            const VkSwapchainCreateInfoKHR& c = kv.second;
            snprintf(line, sizeof line, "  %ux%u %s presentMode=%d minImages=%u usage=0x%x\n", c.imageExtent.width,
                     c.imageExtent.height, Fmt(c.imageFormat).c_str(), (int)c.presentMode, c.minImageCount,
                     (unsigned)c.imageUsage);
            out += line;
        }

        std::vector<const SamplerInfo*> smp;
        for (auto& kv : g_samplers) smp.push_back(&kv.second);
        std::sort(smp.begin(), smp.end(), [](const SamplerInfo* a, const SamplerInfo* b) { return a->id < b->id; });
        snprintf(line, sizeof line, "\n== Samplers (%u live)\n", (unsigned)smp.size());
        out += line;
        for (auto* s : smp) out += "  " + SamplerText(*s) + "\n";

        out +=
            "\n== Draws: which shader reads which texture with which sampler\n"
            "   (target = framebuffer size, SW = drawn into the swapchain, RT = the texture is itself a render target)\n";
        snprintf(line, sizeof line, "  %-5s %-5s %-9s %-7s %-14s %10s %7s  %-24s %s\n", "frag", "vert", "binding",
                 "sampler", "target", "draws", "images", "texture sizes", "formats / flags");
        out += line;
        for (auto& kv : g_stats) {
            const StatKey& k = kv.first;
            const Stat& s = kv.second;
            char bind[32], smpName[16], target[32], sizes[64];
            if (std::get<3>(k) == UINT32_MAX)
                snprintf(bind, sizeof bind, "(none)");
            else
                snprintf(bind, sizeof bind, "%u.b%u[%u]", std::get<2>(k), std::get<3>(k) >> 16, std::get<3>(k) & 0xffff);
            int sid = std::get<4>(k);
            if (sid >= 0)
                snprintf(smpName, sizeof smpName, "S%d", sid);
            else
                snprintf(smpName, sizeof smpName, "%s", sid == -1 ? "S??" : "-");
            snprintf(target, sizeof target, "%ux%u%s", std::get<5>(k), std::get<6>(k), std::get<7>(k) ? " SW" : "");
            if (s.maxW)
                snprintf(sizes, sizeof sizes, "%ux%u..%ux%u", s.minW, s.minH, s.maxW, s.maxH);
            else
                snprintf(sizes, sizeof sizes, "-");
            std::string fl;
            for (int f : s.formats) fl += Fmt(f) + " ";
            if (s.renderTargetSource) fl += "RT";
            snprintf(line, sizeof line, "  %-5s %-5s %-9s %-7s %-14s %10llu %7u  %-24s %s\n",
                     ShaderName(std::get<0>(k)).c_str(), ShaderName(std::get<1>(k)).c_str(), bind, smpName, target,
                     (unsigned long long)s.draws, (unsigned)s.images.size(), sizes, fl.c_str());
            out += line;
        }

        out += "\n== Blits (vkCmdBlitImage)\n";
        for (auto& kv : g_blits) {
            const BlitKey& k = kv.first;
            snprintf(line, sizeof line, "  %ux%u%s %s -> %ux%u%s %s filter=%s  x%llu\n", std::get<0>(k), std::get<1>(k),
                     std::get<5>(k) ? " SW" : "", Fmt(std::get<7>(k)).c_str(), std::get<2>(k), std::get<3>(k),
                     std::get<6>(k) ? " SW" : "", Fmt(std::get<8>(k)).c_str(), FilterName(std::get<4>(k)),
                     (unsigned long long)kv.second);
            out += line;
        }
        out += "\n== Image copies (vkCmdCopyImage, region sizes)\n";
        for (auto& kv : g_copies) {
            const CopyKey& k = kv.first;
            snprintf(line, sizeof line, "  %ux%u -> %ux%u%s  x%llu\n", std::get<0>(k), std::get<1>(k), std::get<2>(k),
                     std::get<3>(k), std::get<4>(k) ? " SW" : "", (unsigned long long)kv.second);
            out += line;
        }
        out += "\n== Pipelines\n";
        std::vector<std::pair<uint64_t, PipeInfo>> pipes(g_pipes.begin(), g_pipes.end());
        std::sort(pipes.begin(), pipes.end(), [](auto& a, auto& b) { return a.second.id < b.second.id; });
        for (auto& p : pipes) {
            snprintf(line, sizeof line, "  P%d vert %s frag %s\n", p.second.id, ShaderName(p.second.vert).c_str(),
                     ShaderName(p.second.frag).c_str());
            out += line;
        }
        if (!g_unknownShaders.empty()) {
            out += "\n== Shader modules not among the 33 in Sims.exe (dumped as .spv next to this file)\n";
            for (auto& s : g_unknownShaders) out += "  " + s + "\n";
        }
    }
    CreateDirectoryW(g_outDir.c_str(), nullptr);
    FILE* f = nullptr;
    _wfopen_s(&f, (g_outDir + L"\\reticulayer_summary.txt").c_str(), L"w");
    if (f) {
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
    }
    Log("summary written (%s): %llu frames, %llu draws", reason, (unsigned long long)g_frames,
        (unsigned long long)g_draws);
    Log("%s", MemLine("at the summary").c_str());
}
