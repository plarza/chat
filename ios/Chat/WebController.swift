import AuthenticationServices
import SafariServices
import UIKit
import UserNotifications
import WebKit

/// Hosts the web app and gives it what a browser tab can't have: haptics, the keyboard's
/// height as it moves, links in Safari, sign-in through the system's web sheet, the share
/// sheet for downloads, and notifications.
final class WebController: UIViewController {
    private var webView: WKWebView!
    private let bridge = Bridge()
    private var keyboard: CGFloat = 0

    override func loadView() {
        let config = WKWebViewConfiguration()
        config.allowsInlineMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = []
        config.allowsAirPlayForMediaPlayback = true
        config.dataDetectorTypes = []
        config.suppressesIncrementalRendering = false
        config.defaultWebpagePreferences.preferredContentMode = .mobile
        config.preferences.isElementFullscreenEnabled = true
        config.preferences.isTextInteractionEnabled = true
        let content = config.userContentController
        content.addUserScript(WKUserScript(source: Self.bootstrap, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        content.addScriptMessageHandler(bridge, contentWorld: .page, name: "native")
        #if DEBUG
        DebugHarness.install(config)
        #endif

        let webView = WKWebView(frame: .zero, configuration: config)
        webView.isOpaque = false
        webView.backgroundColor = UIColor(named: "Background")
        webView.underPageBackgroundColor = UIColor(named: "Background")
        webView.allowsLinkPreview = false
        webView.allowsBackForwardNavigationGestures = false
        webView.isInspectable = true
        // The page doesn't scroll as a whole; its lists do, each on its own. The keyboard
        // doesn't push it up either: the page makes room for it (see `keyboardChanged`).
        let scroll = webView.scrollView
        scroll.contentInsetAdjustmentBehavior = .never
        scroll.isScrollEnabled = false
        scroll.bounces = false
        scroll.alwaysBounceVertical = false
        scroll.showsVerticalScrollIndicator = false
        scroll.showsHorizontalScrollIndicator = false
        scroll.pinchGestureRecognizer?.isEnabled = false
        scroll.delegate = self
        webView.navigationDelegate = self
        webView.uiDelegate = self
        // Hidden until the app has drawn, so launch goes straight from the launch screen to it.
        webView.alpha = 0
        self.webView = webView
        bridge.controller = self

        let root = UIView()
        root.backgroundColor = UIColor(named: "Background")
        root.addSubview(webView)
        view = root
    }

    override func viewDidLoad() {
        super.viewDidLoad()
        webView.hideInputAccessory()
        Task {
            await AppServer.shared.start()
            webView.load(URLRequest(url: AppServer.origin))
        }
        #if DEBUG
        DebugHarness.poll(webView)
        #endif
        let center = NotificationCenter.default
        center.addObserver(self, selector: #selector(keyboardChanged), name: UIResponder.keyboardWillChangeFrameNotification, object: nil)
        center.addObserver(self, selector: #selector(keyboardChanged), name: UIResponder.keyboardWillHideNotification, object: nil)
        center.addObserver(forName: UIApplication.willEnterForegroundNotification, object: nil, queue: .main) { _ in
            Task { await AppServer.shared.start() }
        }
        UNUserNotificationCenter.current().delegate = bridge
        // In case the page never says it's ready (a crash in it), show it anyway.
        DispatchQueue.main.asyncAfter(deadline: .now() + 4) { [weak self] in self?.reveal() }
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        webView.frame = view.bounds
    }

    func reveal() {
        guard webView.alpha == 0 else { return }
        UIView.animate(withDuration: 0.18) { self.webView.alpha = 1 }
    }

    /// Run a function the page defined on `window.native`, with JSON-able arguments.
    func send(_ event: String, _ detail: [String: Any] = [:]) {
        guard let json = try? JSONSerialization.data(withJSONObject: detail), let arg = String(data: json, encoding: .utf8) else { return }
        webView.evaluateJavaScript("window.native?.receive(\(Self.quote(event)), \(arg))")
    }

    private static func quote(_ s: String) -> String {
        let data = try! JSONSerialization.data(withJSONObject: [s])
        return String(String(data: data, encoding: .utf8)!.dropFirst().dropLast())
    }

    // MARK: Keyboard

    /// The keyboard's height over the page goes to the page as `--keyboard`, with the duration of
    /// its animation, so the page moves up with it rather than being pushed by WebKit.
    @objc private func keyboardChanged(_ n: Notification) {
        let info = n.userInfo ?? [:]
        let end = (info[UIResponder.keyboardFrameEndUserInfoKey] as? CGRect) ?? .zero
        let duration = (info[UIResponder.keyboardAnimationDurationUserInfoKey] as? Double) ?? 0.25
        var height: CGFloat = 0
        if n.name != UIResponder.keyboardWillHideNotification, let window = view.window {
            let frame = view.convert(window.convert(end, from: nil), from: nil)
            height = max(0, view.bounds.maxY - frame.minY)
        }
        guard abs(height - keyboard) > 0.5 else { return }
        keyboard = height
        webView.evaluateJavaScript("window.native?.keyboard(\(height), \(duration))")
    }

    // MARK: Presenting

    func openExternally(_ url: URL) {
        if ["http", "https"].contains(url.scheme?.lowercased()) {
            let safari = SFSafariViewController(url: url)
            safari.dismissButtonStyle = .close
            present(safari, animated: true)
        } else {
            UIApplication.shared.open(url)
        }
    }

    func share(_ items: [Any]) {
        let sheet = UIActivityViewController(activityItems: items, applicationActivities: nil)
        sheet.popoverPresentationController?.sourceView = view
        present(sheet, animated: true)
    }

    private var auth: ASWebAuthenticationSession?
    static let callbackScheme = "network.aza.chat"

    /// OAuth sign-in in the system's web sheet: it has Safari's saved passwords and passkeys, and
    /// the callback (`network.aza.chat:/oauth/callback`) comes straight back here.
    func authenticate(_ url: URL, reply: @escaping (String?) -> Void) {
        let session = ASWebAuthenticationSession(url: url, callback: .customScheme(Self.callbackScheme)) { url, _ in
            reply(url?.absoluteString)
        }
        session.presentationContextProvider = self
        session.prefersEphemeralWebBrowserSession = false
        auth = session
        session.start()
    }
}

extension WebController: ASWebAuthenticationPresentationContextProviding {
    func presentationAnchor(for session: ASWebAuthenticationSession) -> ASPresentationAnchor {
        view.window ?? ASPresentationAnchor()
    }
}

// MARK: - The page doesn't scroll as a whole

extension WebController: UIScrollViewDelegate {
    func scrollViewDidScroll(_ scrollView: UIScrollView) {
        // WebKit scrolls the page to show a focused field above the keyboard; the page has
        // already made room for it, so put it back.
        if scrollView.contentOffset != .zero { scrollView.contentOffset = .zero }
    }

    func viewForZooming(in scrollView: UIScrollView) -> UIView? { nil }
}

// MARK: - Navigation: the app stays in the app, links go to Safari

extension WebController: WKNavigationDelegate, WKUIDelegate {
    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction) async -> WKNavigationActionPolicy {
        guard let url = action.request.url else { return .cancel }
        if action.shouldPerformDownload { return .download }
        let scheme = url.scheme?.lowercased() ?? ""
        if Self.isApp(url) || scheme == "about" || scheme == "blob" || scheme == "data" { return .allow }
        // Frames inside the app (calls, widgets) load what they like; the app itself never leaves.
        if action.targetFrame?.isMainFrame == false { return .allow }
        openExternally(url)
        return .cancel
    }

    func webView(_ webView: WKWebView, decidePolicyFor response: WKNavigationResponse) async -> WKNavigationResponsePolicy {
        response.canShowMIMEType ? .allow : .download
    }

    func webView(_ webView: WKWebView, navigationAction: WKNavigationAction, didBecome download: WKDownload) {
        download.delegate = bridge
    }

    func webView(_ webView: WKWebView, navigationResponse: WKNavigationResponse, didBecome download: WKDownload) {
        download.delegate = bridge
    }

    /// `target=_blank` and `window.open`: in Safari.
    func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration, for action: WKNavigationAction,
                 windowFeatures: WKWindowFeatures) -> WKWebView? {
        if let url = action.request.url, !Self.isApp(url) { openExternally(url) }
        return nil
    }

    static func isApp(_ url: URL) -> Bool {
        url.scheme == "http" && (url.host == "localhost" || url.host == "127.0.0.1") && url.port == Int(AppServer.port)
    }

    /// Calls ask for the camera and microphone; iOS asks the user the first time.
    func webView(_ webView: WKWebView, requestMediaCapturePermissionFor origin: WKSecurityOrigin, initiatedByFrame frame: WKFrameInfo,
                 type: WKMediaCaptureType) async -> WKPermissionDecision {
        .grant
    }

    func webView(_ webView: WKWebView, runJavaScriptAlertPanelWithMessage message: String, initiatedByFrame frame: WKFrameInfo) async {
        await withCheckedContinuation { done in
            let alert = UIAlertController(title: nil, message: message, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in done.resume() })
            present(alert, animated: true)
        }
    }

    func webView(_ webView: WKWebView, runJavaScriptConfirmPanelWithMessage message: String, initiatedByFrame frame: WKFrameInfo) async -> Bool {
        await withCheckedContinuation { done in
            let alert = UIAlertController(title: nil, message: message, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "Cancel", style: .cancel) { _ in done.resume(returning: false) })
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in done.resume(returning: true) })
            present(alert, animated: true)
        }
    }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: any Error) {
        NSLog("[server] navigation failed: \(error)")
    }

    /// The web content process was killed (memory pressure while in the background): start again.
    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) {
        webView.load(URLRequest(url: AppServer.origin))
    }
}

// MARK: - Bootstrap

extension WebController {
    /// Before the app's own scripts: marks the document as the iOS app, keeps the page at its
    /// size (no zoom, which also stops WebKit zooming into small fields), and defines
    /// `window.native` for the app to talk to.
    static let bootstrap = """
    (() => {
      const root = document.documentElement;
      root.dataset.native = 'ios';
      root.style.setProperty('--keyboard', '0px');
      const handler = window.webkit.messageHandlers.native;
      const listeners = new Map();
      window.native = {
        platform: 'ios',
        keyboardHeight: 0,
        post(message) { return handler.postMessage(message); },
        on(event, fn) {
          let set = listeners.get(event);
          if (!set) listeners.set(event, (set = new Set()));
          set.add(fn);
          return () => set.delete(fn);
        },
        receive(event, detail) { for (const fn of listeners.get(event) ?? []) fn(detail); },
        keyboard(height, duration) {
          this.keyboardHeight = height;
          root.style.setProperty('--keyboard-duration', `${Math.round(duration * 1000)}ms`);
          root.style.setProperty('--keyboard', `${height}px`);
          root.toggleAttribute('data-keyboard', height > 0);
          this.receive('keyboard', { height, duration });
        }
      };
      const fix = () => {
        let meta = document.querySelector('meta[name=viewport]');
        if (!meta) return;
        meta.content = 'width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no, viewport-fit=cover';
      };
      if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', fix, { once: true });
      fix();
    })();
    """
}

// MARK: - No form bar above the keyboard

extension WKWebView {
    /// WebKit puts a bar with arrows and Done above the keyboard for every field; a chat app's
    /// composer shouldn't have one. Swap the content view for a subclass that has no accessory.
    func hideInputAccessory() {
        guard let content = scrollView.subviews.first(where: { String(describing: type(of: $0)).hasPrefix("WKContent") }) else { return }
        let base: AnyClass = type(of: content)
        let name = "\(NSStringFromClass(base))_NoAccessory"
        var subclass: AnyClass? = NSClassFromString(name)
        if subclass == nil, let made = objc_allocateClassPair(base, name, 0) {
            let none: @convention(block) (AnyObject) -> UIView? = { _ in nil }
            class_addMethod(made, #selector(getter: UIResponder.inputAccessoryView), imp_implementationWithBlock(none), "@@:")
            objc_registerClassPair(made)
            subclass = made
        }
        if let subclass { object_setClass(content, subclass) }
    }
}
