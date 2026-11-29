// Qt on QRX OS One 64: a widget window with text, a button, a slider and an OpenGL view drawn by
// the host through the GL door; writes what it saw to stdout and quits after a few seconds.
#include <QApplication>
#include <QLabel>
#include <QMainWindow>
#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QSurfaceFormat>
#include <QThread>
#include <QtPlugin>
#include <cstdio>

class GLView : public QOpenGLWidget, protected QOpenGLFunctions
{
public:
    int frames = 0;
protected:
    void initializeGL() override
    {
        initializeOpenGLFunctions();
        std::printf("GL: %s | %s\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
        std::fflush(stdout);
    }
    void paintGL() override
    {
        glClearColor(0.10f, 0.20f, 0.45f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glMatrixMode(GL_PROJECTION); glLoadIdentity();
        glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        glBegin(GL_TRIANGLES);
        glColor3f(1, 0.3f, 0.2f); glVertex2f(-0.7f, -0.6f);
        glColor3f(0.2f, 1, 0.3f); glVertex2f(0.7f, -0.6f);
        glColor3f(0.3f, 0.4f, 1); glVertex2f(0.0f, 0.7f);
        glEnd();
        ++frames;
    }
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QMainWindow w;
    w.setWindowTitle(QStringLiteral("PawCAD Qt test"));
    auto *central = new QWidget;
    auto *lay = new QVBoxLayout(central);
    auto *label = new QLabel(QStringLiteral("Qt %1 on QRX OS One 64, %2 cores")
                             .arg(QString::fromLatin1(qVersion())).arg(QThread::idealThreadCount()));
    GLView *gl = nullptr;
    lay->addWidget(label);
    if (!qEnvironmentVariableIsSet("QTHELLO_NOGL")) {   // QTHELLO_NOGL: widgets only
        gl = new GLView;
        gl->setMinimumSize(320, 200);
        lay->addWidget(gl);
    }
    lay->addWidget(new QPushButton(QStringLiteral("Button")));
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setValue(60);
    lay->addWidget(slider);
    w.setCentralWidget(central);
    w.resize(420, 360);
    w.show();
    QTimer::singleShot(int(qEnvironmentVariableIntValue("QTHELLO_MS") ?: 8000), [&] {
        std::printf("qthello: window %dx%d, GL frames %d, platform %s\n", w.width(), w.height(), gl ? gl->frames : -1,
                    qPrintable(QGuiApplication::platformName()));
        std::fflush(stdout);
        app.quit();
    });
    return app.exec();
}
