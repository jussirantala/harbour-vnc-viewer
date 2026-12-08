Name:       harbour-vnc-viewer
Summary:    VNC remote desktop viewer
Version:    0.2.0
Release:    1
License:    PolyForm-Noncommercial-1.0.0
URL:        https://github.com/jussirantala/harbour-vnc-viewer
Source0:    %{name}-%{version}.tar.bz2
Requires:   sailfishsilica-qt5 >= 0.10.9
Requires:   libkeepalive
BuildRequires:  pkgconfig(sailfishapp) >= 1.0.2
BuildRequires:  pkgconfig(Qt5Core)
BuildRequires:  pkgconfig(Qt5Qml)
BuildRequires:  pkgconfig(Qt5Quick)
BuildRequires:  pkgconfig(zlib)
BuildRequires:  desktop-file-utils
BuildRequires:  qt5-qttools-linguist

%description
View and control a computer running a VNC server (TightVNC, TigerVNC,
x11vnc, RealVNC with VNC password authentication, macOS Screen Sharing in
VNC password mode). Supports Raw, CopyRect, Hextile, Zlib, ZRLE and Tight
encodings, pinch zoom, touch and mouse modes, special keys and clipboard.

%prep
%setup -q -n %{name}-%{version}

%build
%qmake5
make %{?_smp_mflags}

%install
rm -rf %{buildroot}
%qmake5_install
desktop-file-install --delete-original --dir %{buildroot}%{_datadir}/applications \
    %{buildroot}%{_datadir}/applications/*.desktop

%files
%defattr(-,root,root,-)
%{_bindir}/%{name}
%{_datadir}/%{name}
%{_datadir}/applications/%{name}.desktop
%{_datadir}/icons/hicolor/*/apps/%{name}.png
