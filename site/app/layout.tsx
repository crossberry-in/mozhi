import type { Metadata, Viewport } from "next";
import "@fontsource-variable/dm-sans";
import "@fontsource-variable/manrope";
import "@fontsource/jetbrains-mono/400.css";
import "@fontsource/noto-sans-tamil/400.css";
import "./globals.css";
import { Footer, Header } from "@/components/shell";

export const metadata: Metadata = {
  metadataBase: new URL(
    process.env.SITE_URL ||
      process.env.DEPLOY_PRIME_URL ||
      process.env.URL ||
      "http://localhost:3000",
  ),
  title: { default: "Mozhi — Code in your language.", template: "%s · Mozhi" },
  description:
    "Meet Mozhi: a programming language with a native toolchain, a web platform, and a bigger vision. Explore the language, documentation and Universal Build System roadmap.",
  applicationName: "Mozhi",
  icons: { icon: "/brand/mozhi-logo.png", apple: "/brand/mozhi-logo.png" },
  openGraph: {
    title: "Mozhi — Code in your language.",
    description:
      "A small language. A bigger possibility. Explore Mozhi and build something of your own.",
    type: "website",
    images: [
      {
        url: "/brand/mozhi-banner.png",
        width: 1536,
        height: 1024,
        alt: "Official Mozhi banner",
      },
    ],
  },
  twitter: {
    card: "summary_large_image",
    title: "Mozhi — Code in your language.",
    images: ["/brand/mozhi-banner.png"],
  },
};
export const viewport: Viewport = { themeColor: "#f7f8f4" };

export default function RootLayout({
  children,
}: Readonly<{ children: React.ReactNode }>) {
  return (
    <html lang="en">
      <body>
        <a className="skip-link" href="#main">
          Skip to content
        </a>
        <Header />
        <main id="main">{children}</main>
        <Footer />
      </body>
    </html>
  );
}
