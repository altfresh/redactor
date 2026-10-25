import clsx from 'clsx';
import Link from '@docusaurus/Link';
import useDocusaurusContext from '@docusaurus/useDocusaurusContext';
import Layout from '@theme/Layout';
import Head from '@docusaurus/Head';

import './home.css';

export default function Home() {
  const {siteConfig} = useDocusaurusContext();
  return (
    <Layout
      title={`${siteConfig.title} Editor`}
      description="Blazingly fast, lightweight text editor">
      <Head>
        <link href="https://fonts.googleapis.com/css2?family=Space+Mono:wght@400;700&family=DM+Sans:wght@400;500;600&display=swap" rel="stylesheet" />
      </Head>
      <main className="landing-wrap">
        <section className="hero-section">
          <h1>A fast, lightweight<br/>code editor.</h1>
          <p className="hero-sub">
            Built from scratch in C++ with SDL3. Cross-platform, extensible, and runs in the browser.
          </p>
          <div className="hero-actions">
            <a href="#download" className="btn btn-primary">Download</a>
            <Link to="/redactor.html" className="btn btn-outline">Try in browser</Link>
          </div>
          <div className="hero-screen">
            <div className="editor-chrome">
              <div className="editor-titlebar">
                <span className="editor-dot"></span>
                <span className="editor-dot"></span>
                <span className="editor-dot"></span>
                <span className="editor-tab">main.cpp</span>
              </div>
              <iframe className="editor-embed" src="/redactor.html?--embed&main.cpp" title="Redactor editor showing main.cpp"></iframe>
            </div>
          </div>
        </section>

        <section className="landing-section" id="features">
          <h2>Features</h2>
          <p className="landing-section-sub">Everything you need. Nothing you don't.</p>
          <div className="features-grid">
            <div className="fcard">
              <h3>Syntax highlighting</h3>
              <p>Tree-sitter parsing for C/C++, Python, Markdown, HTML, CSS, JSON, and more.</p>
            </div>
            <div className="fcard">
              <h3>Integrated terminal</h3>
              <p>Full PTY-backed terminal emulator. Run commands without switching windows.</p>
            </div>
            <div className="fcard">
              <h3>Git</h3>
              <p>Clone, diff, log, and resolve merge conflicts directly from the editor.</p>
            </div>
            <div className="fcard">
              <h3>Language servers</h3>
              <p>Completion, diagnostics, go-to-definition, hover, and rename via LSP.</p>
            </div>
            <div className="fcard">
              <h3>Extensible</h3>
              <p>Plugin system with an embedded Umka scripting language and sandboxed execution.</p>
            </div>
            <div className="fcard">
              <h3>Cross-platform</h3>
              <p>Linux, macOS, Windows, and experimentally in the browser via WebAssembly.</p>
            </div>
          </div>
        </section>

        <section className="landing-section" id="demo">
          <h2>Try it in the browser</h2>
          <p className="landing-section-sub">Experimental &mdash; terminal and LSP are desktop-only. Your files live in a virtual file system in your browser and persist across reloads.</p>
          <div className="demo-frame">
            <iframe src="/redactor.html" title="Redactor in the browser" loading="lazy"></iframe>
          </div>
          <Link className="demo-open" to="/redactor.html">Open full screen &rarr;</Link>
        </section>

        <section className="landing-section" id="download">
          <h2>Download</h2>
          <p className="landing-section-sub">Pre-release. A ready-to-run build for Linux; on macOS and Windows, build it from source.</p>
          <div className="dl-grid">
            <div className="dl-card">
              <div className="os-label">Linux</div>
              <p className="os-detail">x86_64 &middot; .tar.gz<br/>glibc 2.38+ (Ubuntu 24.04, Debian 13, Fedora 39 or newer)</p>
              <a href="/downloads/redactor-linux-x86_64.tar.gz" className="btn btn-primary" download>Download</a>
            </div>
            <div className="dl-card">
              <div className="os-label">macOS</div>
              <p className="os-detail">Source &middot; .zip<br/>Needs CMake, a C++20 compiler and SDL3</p>
              <a href="/downloads/redactor-source.zip" className="btn btn-outline" download>Download source</a>
            </div>
            <div className="dl-card">
              <div className="os-label">Windows</div>
              <p className="os-detail">Source &middot; .zip<br/>Needs CMake, Visual Studio 2022 and SDL3</p>
              <a href="/downloads/redactor-source.zip" className="btn btn-outline" download>Download source</a>
            </div>
          </div>
          <div className="build-block">
            <span className="cm"># linux: extract and run</span><br/>
            tar xzf redactor-linux-x86_64.tar.gz<br/>
            ./redactor-linux-x86_64/redactor<br/>
            <br/>
            <span className="cm"># macOS / windows: build from source</span><br/>
            unzip redactor-source.zip &amp;&amp; cd redactor<br/>
            cmake -B build &amp;&amp; cmake --build build --config Release
          </div>
        </section>
      </main>
    </Layout>
  );
}
