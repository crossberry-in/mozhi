"use client";

import { useEffect, useState } from "react";
import { ArrowUpRight, GitCommit, RefreshCw } from "lucide-react";

type ActivityItem = {
  short_sha: string;
  message: string;
  author: string;
  committed_at: string | null;
  url: string;
  repository: string;
};

type Feed = {
  updated_at: string | null;
  items: ActivityItem[];
  partial?: boolean;
};

type Health = {
  ok: boolean;
  feed_updated_at: string | null;
  runtime: string;
};

function relativeTime(value: string | null): string {
  if (!value) return "நேரம் தெரியவில்லை";
  const seconds = Math.max(
    0,
    Math.floor((Date.now() - new Date(value).getTime()) / 1000),
  );
  if (seconds < 60) return "இப்போது";
  if (seconds < 3600) {
    return `${Math.floor(seconds / 60)} நிமிடங்களுக்கு முன்`;
  }
  if (seconds < 86400) {
    return `${Math.floor(seconds / 3600)} மணி நேரத்திற்கு முன்`;
  }
  return `${Math.floor(seconds / 86400)} நாட்களுக்கு முன்`;
}

export function ActivityFeed() {
  const [feed, setFeed] = useState<Feed | null>(null);
  const [health, setHealth] = useState<Health | null>(null);
  const [loading, setLoading] = useState(true);

  useEffect(() => {
    let active = true;
    const refresh = async () => {
      try {
        const [feedResponse, healthResponse] = await Promise.all([
          fetch("/api/activity.json", { cache: "no-store" }),
          fetch("/api/health.json", { cache: "no-store" }),
        ]);
        if (!feedResponse.ok || !healthResponse.ok) {
          throw new Error("Feed unavailable");
        }
        const [nextFeed, nextHealth] = await Promise.all([
          feedResponse.json() as Promise<Feed>,
          healthResponse.json() as Promise<Health>,
        ]);
        if (active) {
          setFeed(nextFeed);
          setHealth(nextHealth);
        }
      } catch {
        if (active) setHealth(null);
      } finally {
        if (active) setLoading(false);
      }
    };
    void refresh();
    const timer = window.setInterval(refresh, 60_000);
    return () => {
      active = false;
      window.clearInterval(timer);
    };
  }, []);

  return (
    <section className="activity-section">
      <div className="container activity-inner">
        <div className="activity-heading">
          <div>
            <span className="kicker">
              <span />
              PROJECT PULSE
            </span>
            <h2>Latest from Mozhi.</h2>
            <p>
              குறியீடு மற்றும் ஆவணத் தளத்தில் வெளியாகும் சமீபத்திய மாற்றங்கள்.
            </p>
          </div>
          <div className="activity-health" aria-live="polite">
            <span
              className={
                health?.ok ? "status-dot" : "status-dot activity-dot-off"
              }
            />
            {loading
              ? "பதிவுகள் ஏற்றப்படுகின்றன"
              : health?.ok
                ? "Python பின்னணி feed செயல்பாட்டில் உள்ளது"
                : "பதிவுகளைப் பெற முடியவில்லை"}
          </div>
        </div>
        <div className="activity-list">
          {feed?.items?.length ? (
            feed.items.slice(0, 8).map((item) => (
              <article
                className="activity-item"
                key={item.repository + item.short_sha}
              >
                <span className="activity-icon">
                  <GitCommit size={17} />
                </span>
                <div className="activity-content">
                  <a
                    href={item.url}
                    target="_blank"
                    rel="noreferrer"
                    className="activity-message"
                  >
                    {item.message}
                    <ArrowUpRight size={13} />
                  </a>
                  <div className="activity-meta">
                    <span>{item.repository}</span>
                    <span>{item.author}</span>
                    <time dateTime={item.committed_at ?? undefined}>
                      {relativeTime(item.committed_at)}
                    </time>
                    <code>{item.short_sha}</code>
                  </div>
                </div>
              </article>
            ))
          ) : (
            <p className="activity-empty">
              {loading
                ? "சமீபத்திய commit பதிவுகள் ஏற்றப்படுகின்றன…"
                : "இன்னும் பதிவுகள் இல்லை. பின்னர் மீண்டும் பார்க்கவும்."}
            </p>
          )}
        </div>
        <div className="activity-foot">
          <span>
            <RefreshCw size={12} />
            ஒவ்வொரு 5 நிமிடத்திற்கும் பின்னணி புதுப்பிப்பு
          </span>
          <a
            href="https://github.com/crossberry-in/mozhi/commits/main"
            target="_blank"
            rel="noreferrer"
          >
            GitHub commits <ArrowUpRight size={13} />
          </a>
        </div>
      </div>
    </section>
  );
}
