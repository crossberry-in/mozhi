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
      "https://crossberry.vercel.app",
  ),
  title: { default: "Mozhi — Code in your language.", template: "%s · Mozhi" },
  description:
    "Mozhi is a proprietary closed-source programming language with a native toolchain and web platform. Explore CLI guides, language documentation and the Universal Build System roadmap. All Rights Reserved.",
  applicationName: "Mozhi",
  icons: { icon: "/brand/mozhi-logo.png", apple: "/brand/mozhi-logo.png" },
  openGraph: {
    title: "Mozhi — Code in your language.",
    description:
      "A small language. A bigger possibility. Proprietary Software – All Rights Reserved. Explore Mozhi documentation and examples.",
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
