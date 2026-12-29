    // The pictures in between: the part of GlRenderer (gs_gl_renderer.cpp, which includes this) behind SetFrameRate.

    constexpr double kVBlank = 0.016667; // seconds, as the console's clock runs (EeScheduler)

    double secondsNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    // The console's vblank to show at a moment. With the steps' lock.
    double GlRenderer::shownTick(double when) const { return m_shownFrom + (when - m_shownSince) / m_period; }

    void GlRenderer::Place(float x, float y)
    {
        constexpr float kMiddle = 256.0f;
        if (m_wantedRate.load(std::memory_order_relaxed) > 30 && m_places.size() < 256u)
            m_places.push_back({kMiddle + (x - kMiddle) * m_narrow, y}); // as the 2D around it
    }

    // The primitive just added to `run`, from `firstVertex` on.
    void GlRenderer::record(const Run &run, const GSDrawState &state, size_t firstVertex, bool solid)
    {
        Record &r = m_records[run.state.fbp];
        r.idle = 0;
        const uint32_t count = static_cast<uint32_t>(m_vertices.size() - firstVertex), first = static_cast<uint32_t>(r.frame.vertices.size());
        if (count == 0u)
            return;
        const Vertex *v = &m_vertices[firstVertex];
        r.frame.vertices.insert(r.frame.vertices.end(), v, v + count);
        const bool newRun = r.runs.empty() || std::memcmp(&r.runs.back().state, &run.state, sizeof(State)) != 0;
        if (newRun)
            r.runs.push_back({run.state, first, 0u});
        r.runs.back().count += count;

        const uint32_t packet = static_cast<uint32_t>((state.dimx & ps2_gs_mark::Packet) >> 43u);
        if (newRun || !solid || !r.frame.packets.back().solid || r.packet != packet)
        {
            ps2_blend::Packet p;
            p.first = first;
            p.texture = run.state.textured ? run.state.texture : 0u;
            p.kind = state.prim.type | (state.prim.fst ? 16u : 0u) | (state.prim.abe ? 32u : 0u) | (solid ? 64u : 0u);
            p.solid = solid;
            p.perspective = solid && state.prim.tme && !state.prim.fst;
            r.frame.packets.push_back(p);
        }
        r.frame.packets.back().count += count;
        r.packet = packet;

        if (!r.whole && state.prim.type == GS_PRIM_SPRITE && !run.state.blend && run.state.alphaMode == 1u && (run.state.colorMask & 7u) == 7u)
        {
            const Vertex &a = v[0], &b = v[4]; // its corners
            r.whole = a.x <= 0.5f && a.y <= 0.5f && b.x >= static_cast<float>(run.state.fbw * 64u) - 0.5f && b.y >= static_cast<float>(run.state.scissor[3]);
            r.loaded = r.loaded && !r.whole; // whatever was there is gone
        }
        if (r.whole && !m_places.empty())
        {
            r.frame.places.insert(r.frame.places.end(), m_places.begin(), m_places.end());
            m_places.clear();
        }
    }

    // The console's thread, once a picture is out as the game drew it.
    void GlRenderer::pushStep(const GSPresentationRequest &display, const Target &target, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
    {
        if (m_wantedRate.load() <= 30)
        {
            if (!m_records.empty())
            {
                m_records.clear();
                m_lastShown = ~0u;
                std::unique_lock<std::mutex> jobs(m_jobMutex);
                for (const Job &job : m_jobs)
                    if (job.step->fence)
                        ps2_gl::DeleteSync(job.step->fence);
                m_jobs.clear();
                m_jobChange.wait(jobs, [&] { return !m_working; });
                m_hasBefore = false;
                std::lock_guard<std::mutex> lock(m_stepMutex);
                m_arrivals.clear();
            }
            return;
        }
        // What is drawn elsewhere (the next picture, or something never shown).
        std::erase_if(m_records, [&](auto &entry) { return entry.first != target.fbp && ++entry.second.idle > 8u; });

        Record &r = m_records[target.fbp];
        const bool nothing = r.runs.empty() && !r.loaded, same = m_lastShown == target.fbp;
        m_lastShown = target.fbp;
        if (nothing && same)
            return; // the same picture as before

        auto step = std::make_shared<Step>();
        step->tick = display.vsyncTick;
        step->pushed = secondsNow();
        uint32_t zbp = kNoDepth;
        bool oneDepth = true;
        for (const Run &run : r.runs)
        {
            oneDepth = oneDepth && (run.state.zbp == kNoDepth || zbp == kNoDepth || run.state.zbp == zbp);
            zbp = run.state.zbp == kNoDepth ? zbp : run.state.zbp;
        }
        step->drawable = r.whole && !r.loaded && oneDepth && !r.runs.empty();
        if (static const bool stats = std::getenv("PS2X_GS_STATS") != nullptr; stats && !step->drawable)
            std::fprintf(stderr, "[blend] tick %llu shown as it came:%s%s%s%s\n", static_cast<unsigned long long>(display.vsyncTick), r.runs.empty() ? " nothing drawn" : "",
                         r.whole ? "" : " not from nothing", r.loaded ? " from memory" : "", oneDepth ? "" : " two depths");
        Job job;
        if (step->drawable)
        {
            step->runs = std::move(r.runs);
            step->targetWidth = target.width;
            step->targetHeight = target.height;
            step->x = x;
            step->y = y;
            step->width = width;
            step->height = height;
            step->scale = m_detail;
            step->fence = ps2_gl::FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            ps2_gl::Flush();
            job.frame = std::move(r.frame);
        }
        job.step = std::move(step);
        r.runs.clear();
        r.whole = r.loaded = false;
        r.packet = ~0u;

        std::vector<GLsync> old;
        {
            std::lock_guard<std::mutex> steps(m_stepMutex);
            old.swap(m_oldFences);
        }
        for (const GLsync fence : old)
            ps2_gl::DeleteSync(fence);

        std::unique_lock<std::mutex> lock(m_jobMutex);
        if (!m_matching.joinable())
            m_matching = std::thread([this] { matchSteps(); });
        m_jobChange.wait(lock, [&] { return m_jobs.size() < 2u; }); // the game waits only for one that cannot keep up at all
        m_jobs.push_back(std::move(job));
        if (!m_freeFrames.empty())
        {
            r.frame = std::move(m_freeFrames.back());
            m_freeFrames.pop_back();
        }
        r.frame.clear();
        lock.unlock();
        m_jobChange.notify_all();
    }

    // The matching thread.
    void GlRenderer::matchSteps()
    {
        std::unique_lock<std::mutex> lock(m_jobMutex);
        for (;;)
        {
            m_jobChange.wait(lock, [&] { return m_leaving || !m_jobs.empty(); });
            if (m_leaving)
                return;
            Job job = std::move(m_jobs.front());
            m_jobs.pop_front();
            m_working = true;
            lock.unlock();
            m_jobChange.notify_all();
            finishStep(job);
            lock.lock();
            m_working = false;
            if (job.frame.vertices.capacity() != 0u && m_freeFrames.size() < 4u)
                m_freeFrames.push_back(std::move(job.frame));
            m_jobChange.notify_all();
        }
    }

    void GlRenderer::finishStep(Job &job)
    {
        const double began = secondsNow();
        std::shared_ptr<Step> &step = job.step;
        if (step->drawable)
        {
            ps2_blend::Report report;
            if (m_hasBefore)
                report = m_matcher.match(m_before, job.frame, m_beforeVertices);
            else
                report.cut = "nothing before it";
            step->blend = report.cut == nullptr;
            {
                std::lock_guard<std::mutex> lock(m_stepMutex);
                if (!m_freeVertices.empty())
                {
                    step->vertices = std::move(m_freeVertices.back());
                    m_freeVertices.pop_back();
                }
            }
            const std::vector<Vertex> &vertices = job.frame.vertices;
            step->vertices.resize(vertices.size());
            for (size_t i = 0; i < vertices.size(); ++i)
            {
                BlendVertex &v = step->vertices[i];
                v.now = vertices[i];
                if (step->blend)
                    v.before = m_beforeVertices[i];
                else
                {
                    v.before = {};
                    std::memcpy(v.before.rgba, vertices[i].rgba, 4);
                }
            }
            if (static const bool stats = std::getenv("PS2X_GS_STATS") != nullptr; stats && (report.cut || step->tick % 120u < 2u))
                std::fprintf(stderr, "[blend] tick %llu matched %.3f camera %.2f followed %u still %u of %zu in %.1f ms%s%s\n", static_cast<unsigned long long>(step->tick), report.matched,
                             report.cameraAgrees, report.followed, report.still, vertices.size() / 3u, (secondsNow() - began) * 1e3, report.cut ? " cut: " : "", report.cut ? report.cut : "");
            std::swap(m_before, job.frame);
        }
        m_hasBefore = step->drawable;

        // How the console's vblanks go by: pictures come late, never early, and a computer that cannot keep up makes them
        // longer. What is shown stays far enough behind to have the next picture in time, at the pace the game is drawing.
        std::lock_guard<std::mutex> lock(m_stepMutex);
        const double now = secondsNow();
        if (!m_arrivals.empty() && (step->tick <= m_arrivals.back().tick || step->tick > m_arrivals.back().tick + 30u))
            m_arrivals.clear();
        m_arrivals.push_back({step->tick, now});
        if (m_arrivals.size() > 16u)
            m_arrivals.pop_front();
        const Arrival &first = m_arrivals.front();
        const double wasAt = shownTick(now);
        m_period = kVBlank;
        if (m_arrivals.size() > 4u)
            m_period = std::clamp((now - first.when) / static_cast<double>(step->tick - first.tick), kVBlank, 3.0 * kVBlank);
        double latest = 0.0; // the vblank it is now, from the picture that was the least late
        uint64_t gap = 1u;
        for (size_t i = 0; i < m_arrivals.size(); ++i)
        {
            latest = std::max(latest, static_cast<double>(m_arrivals[i].tick) + (now - m_arrivals[i].when) / m_period);
            if (i)
                gap = std::max(gap, std::min<uint64_t>(m_arrivals[i].tick - m_arrivals[i - 1].tick, 4u));
        }
        double late = 0.0; // how much later than that one the others came
        for (const Arrival &a : m_arrivals)
            late = std::max(late, latest - (now - a.when) / m_period - static_cast<double>(a.tick));
        const double wanted = latest - static_cast<double>(gap) - std::clamp(late + 0.25, 0.5, 2.0);
        m_shownFrom = std::fabs(wanted - wasAt) > 6.0 ? wanted : wasAt + (wanted - wasAt) * 0.1;
        m_shownSince = now;
        // How long after the game drew it this picture is on the screen whole (developers).
        if (static const bool stats = std::getenv("PS2X_GS_STATS") != nullptr; stats && step->drawable)
        {
            m_statBehind += now - step->pushed + (static_cast<double>(step->tick) - m_shownFrom) * m_period;
            m_statMatching += now - step->pushed;
            m_statLateness += late;
            m_statGap += static_cast<double>(gap);
            if (++m_statSteps == 120u)
            {
                std::fprintf(stderr, "[blend] shown whole %.1f ms after the game drew it: matching %.1f ms, %.2f vblanks between pictures, %.2f late\n", m_statBehind / 120.0 * 1e3,
                             m_statMatching / 120.0 * 1e3, m_statGap / 120.0, m_statLateness / 120.0);
                m_statBehind = m_statMatching = m_statLateness = m_statGap = 0.0;
                m_statSteps = 0u;
            }
        }
        m_steps.push_back(std::move(step));
        while (m_steps.size() > 8u) // nobody is looking
        {
            retire(std::move(m_steps.front()));
            m_steps.pop_front();
        }
    }

    // With the steps' lock. The window's thread may still be drawing from it: the last one to let go gives the buffer back.
    void GlRenderer::retire(std::shared_ptr<Step> step)
    {
        if (!step || step.use_count() != 1)
            return;
        if (step->fence)
            m_oldFences.push_back(step->fence);
        if (step->buffer)
            m_freeBuffers.push_back(step->buffer);
        if (step->vertices.capacity() != 0u)
            m_freeVertices.push_back(std::move(step->vertices)); // never drawn
    }

    // The window's thread, the first time it draws from `step`.
    void GlRenderer::uploadStep(Step &step)
    {
        {
            std::lock_guard<std::mutex> lock(m_stepMutex);
            if (!m_freeBuffers.empty())
            {
                step.buffer = m_freeBuffers.back();
                m_freeBuffers.pop_back();
            }
        }
        if (!step.buffer)
            ps2_gl::GenBuffers(1, &step.buffer);
        ps2_gl::BindBuffer(GL_ARRAY_BUFFER, step.buffer);
        ps2_gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(step.vertices.size() * sizeof(BlendVertex)), step.vertices.data(), GL_STREAM_DRAW);
        std::lock_guard<std::mutex> lock(m_stepMutex);
        m_freeVertices.push_back(std::move(step.vertices));
    }

    // The window's thread: `step` as it was at `at`, from the picture before it (0) to itself (1), into the picture given.
    void GlRenderer::drawStep(const Step &step, float at, int detail)
    {
        const uint32_t scale = static_cast<uint32_t>(detail), width = step.width * scale, height = step.height * scale;
        if (!m_blendProgram.id)
        {
            m_blendProgram = makeProgram(kBlendVertexShader);
            ps2_gl::GenVertexArrays(1, &m_blendVertexArray);
            ps2_gl::GenFramebuffers(1, &m_blendFramebuffer);
        }
        const bool resized = m_blendWidth != width || m_blendHeight != height;
        if (resized)
        {
            if (m_blendTexture)
            {
                deleteTexture(m_blendTexture);
                deleteTexture(m_blendDepth);
            }
            m_blendWidth = width;
            m_blendHeight = height;
            m_blendTexture = makeTexture(GL_RGBA8, width, height, GL_RGBA, GL_UNSIGNED_BYTE);
            m_blendDepth = makeTexture(GL_DEPTH_COMPONENT32F, width, height, GL_DEPTH_COMPONENT, GL_FLOAT);
        }
        ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, m_blendFramebuffer);
        if (resized)
        {
            ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_blendTexture, 0);
            ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_blendDepth, 0);
        }
        ps2_gl::Disable(GL_SCISSOR_TEST);
        ps2_gl::Disable(GL_CULL_FACE);
        ps2_gl::Disable(GL_DITHER);
        ps2_gl::ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        ps2_gl::DepthMask(GL_TRUE);
        ps2_gl::ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        ps2_gl::ClearDepth(0.0);
        ps2_gl::Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        ps2_gl::BindVertexArray(m_blendVertexArray);
        ps2_gl::BindBuffer(GL_ARRAY_BUFFER, step.buffer);
        vertexLayout(sizeof(BlendVertex));
        const int left = static_cast<int>(step.x), top = static_cast<int>(step.y);
        ps2_gl::Viewport(-left * detail, -top * detail, static_cast<GLsizei>(step.targetWidth * scale), static_cast<GLsizei>(step.targetHeight * scale));
        ps2_gl::UseProgram(m_blendProgram.id);
        ps2_gl::Uniform2f(m_blendProgram.size, static_cast<float>(step.targetWidth), static_cast<float>(step.targetHeight));
        ps2_gl::Uniform1f(m_blendProgram.at, at);
        drawRuns(step.runs, m_blendProgram, detail, false, [&](const State &) { return std::pair<int, int>{left, top}; });
        // The console's alpha means nothing to the window.
        ps2_gl::ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
        ps2_gl::Clear(GL_COLOR_BUFFER_BIT);
        ps2_gl::ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        ps2_gl::BindVertexArray(0);
    }

    // What the card has finished of the ones timed.
    void GlRenderer::takeTimes()
    {
        for (size_t i = 0; i < m_timers.size(); ++i)
        {
            Timer &t = m_timers[(m_nextTimer + i) % m_timers.size()]; // the oldest first
            if (!t.running)
                continue;
            GLuint done = 0;
            ps2_gl::GetQueryObjectuiv(t.query, GL_QUERY_RESULT_AVAILABLE, &done);
            if (!done)
                return;
            GLuint64 took = 0;
            ps2_gl::GetQueryObjectui64v(t.query, GL_QUERY_RESULT, &took);
            t.running = false;
            m_pace.took(t.drawn, static_cast<double>(took) * 1e-9, secondsNow());
        }
    }

    GSGpuRenderer::Picture GlRenderer::newestFront()
    {
        std::lock_guard<std::mutex> lock(m_frontMutex);
        if (m_newest < 0)
            return {};
        m_shown = m_newest;
        Front &front = m_fronts[static_cast<size_t>(m_shown)];
        if (front.fence)
            ps2_gl::WaitSync(front.fence, 0, GL_TIMEOUT_IGNORED);
        return {front.texture, front.width, front.height, front.serial};
    }

    GSGpuRenderer::Picture GlRenderer::Acquire()
    {
        const int rate = m_wantedRate.load();
        const auto showFront = [&]
        {
            // Numbered with the ones made here: they alternate.
            Picture p = newestFront();
            if (p.serial != m_shownFront || p.texture != m_picture.texture)
                ++m_shownSerial;
            m_shownFront = p.serial;
            p.serial = p.texture ? m_shownSerial : 0u;
            m_picture = p;
            m_drawnAt = -1.0f;
            return p;
        };
        const double now = secondsNow();
        if (rate > 30 && m_drawnAt >= 0.0f && now < m_due - 0.0005)
            return m_picture;

        std::shared_ptr<Step> step;
        float at = 1.0f;
        bool late = false;
        {
            std::lock_guard<std::mutex> lock(m_stepMutex);
            if (rate > 30 && !m_steps.empty())
            {
                const double tick = shownTick(now);
                while (m_steps.size() > 1u && static_cast<double>(m_steps[1]->tick) < tick)
                {
                    retire(std::move(m_steps.front()));
                    m_steps.pop_front();
                }
                step = m_steps.front();
                late = m_steps.size() == 1u && static_cast<double>(step->tick) + 4.0 > tick; // the next one should be here
                if (m_steps.size() > 1u && static_cast<double>(step->tick) < tick)
                {
                    const std::shared_ptr<Step> &next = m_steps[1];
                    if (next->blend && step->drawable)
                    {
                        at = static_cast<float>((tick - static_cast<double>(step->tick)) / static_cast<double>(next->tick - step->tick));
                        step = next;
                    }
                }
            }
        }
        if (!step || !step->drawable)
            return showFront();
        if (static const bool stats = std::getenv("PS2X_GS_STATS") != nullptr; stats)
        {
            m_statLate += late && !m_wasLate;
            m_wasLate = late;
            if (now - m_statSince >= 5.0)
            {
                std::fprintf(stderr, "[blend] %.1f pictures a second, %u times without the next one, vblanks of %.2f ms, %dx, one of %d, load %.2f\n", m_statMade / (now - m_statSince), m_statLate,
                             m_period * 1000.0, m_pace.choice().scale, m_pace.choice().every, m_pace.load());
                m_statSince = now;
                m_statMade = m_statLate = 0;
            }
        }
        if (step == m_drawnStep && at == m_drawnAt)
            return m_picture;
        ++m_statMade;
        if (step->fence)
            ps2_gl::WaitSync(step->fence, 0, GL_TIMEOUT_IGNORED);
        if (!step->buffer)
            uploadStep(*step);
        const int windowHeight = m_windowHeight.load(), rows = static_cast<int>(std::max(step->height, 1u));
        m_pace.want(step->scale, rate, windowHeight > 0 ? (windowHeight + rows - 1) / rows : step->scale, m_refresh.load());
        const ps2_blend::Pace::Choice choice = m_pace.choice();
        Timer &timer = m_timers[m_nextTimer];
        const bool timed = ps2_gl::BeginQuery != nullptr && !timer.running;
        if (timed)
        {
            if (!timer.query)
                ps2_gl::GenQueries(1, &timer.query);
            ps2_gl::BeginQuery(GL_TIME_ELAPSED, timer.query);
        }
        drawStep(*step, at, choice.scale);
        if (timed)
        {
            ps2_gl::EndQuery(GL_TIME_ELAPSED);
            timer.running = true;
            timer.drawn = choice;
            m_nextTimer = (m_nextTimer + 1u) % m_timers.size();
        }
        takeTimes();
        const double period = static_cast<double>(choice.every) / rate;
        m_due = m_due + period < now ? now + period : m_due + period;
        m_drawnAt = at;
        {
            std::lock_guard<std::mutex> lock(m_stepMutex);
            std::swap(m_drawnStep, step);
            if (step != m_drawnStep)
                retire(std::move(step));
        }
        m_picture = {m_blendTexture, m_blendWidth, m_blendHeight, ++m_shownSerial};
        return m_picture;
    }
